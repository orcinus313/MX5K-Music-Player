#include "app.hpp"
#include "blank.hpp"
#include "display.hpp"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>

#include <unistd.h>

#include <csignal>
#include <cstring>
#include <ctime>
#include <stdexcept>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t stopRequested = 0;
void stopSignal(int) { stopRequested = 1; }

Options options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--trace") { o.trace = true; continue; }
        auto* value = key == "--font" ? &o.font : key == "--data" ? &o.data : key == "--music" ? &o.music : key == "--pictures" ? &o.pictures : nullptr;
        if (!value || ++i == argc) throw std::runtime_error("Usage: mx5kplayer --font <file> --data <folder> --music <folder> --pictures <folder>");
        *value = argv[i];
    }
    if (o.font.empty() || o.data.empty() || o.music.empty() || o.pictures.empty()) throw std::runtime_error("--font, --data, --music and --pictures are needed");
    return o;
}
struct Libraries {
    Libraries() {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
        if (TTF_Init() != 0) throw std::runtime_error(TTF_GetError());
        const int formats = IMG_INIT_JPG | IMG_INIT_PNG;
        if ((IMG_Init(formats) & formats) != formats) std::printf("Pictures: %s\n", IMG_GetError());
    }
    ~Libraries() {
        IMG_Quit();
        TTF_Quit();
        SDL_Quit();
    }
};
struct Destroy {
    void operator()(SDL_Renderer* renderer) const { SDL_DestroyRenderer(renderer); }
};

// Keeps what is drawn as a PNG file in the folder.
bool savePicture(SDL_Renderer* renderer, const std::filesystem::path& folder) {
    int width = 0, height = 0;
    SDL_GetRendererOutputSize(renderer, &width, &height);
    const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> picture(
        SDL_CreateRGBSurfaceWithFormat(0, width, height, 24, SDL_PIXELFORMAT_RGB24), SDL_FreeSurface);
    char name[40]{};
    const auto time = std::time(nullptr);
    std::strftime(name, sizeof name, "screenshot-%Y%m%d-%H%M%S", std::localtime(&time));
    // The clock may stand still or go back, so an older picture is never written over.
    std::filesystem::path path = folder / (std::string(name) + ".png");
    std::error_code error;
    for (int i = 2; std::filesystem::exists(path, error); ++i) path = folder / (name + ("-" + std::to_string(i)) + ".png");
    if (!picture || SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_RGB24, picture->pixels, picture->pitch) != 0 ||
        IMG_SavePNG(picture.get(), path.c_str()) != 0) {
        std::printf("Picture of the screen: %s\n", SDL_GetError());
        std::filesystem::remove(path, error);  // A full card leaves a part of it.
        return false;
    }
    std::printf("Picture of the screen: %s, %dx%d\n", path.c_str(), width, height);
    return true;
}

// Buttons that do one thing when pressed and another when held.
class Buttons {
public:
    Buttons(App& app, Blank& blank) : app_(app), blank_(blank) {}

    // True when the screen has to be drawn again.
    bool take(const SDL_Event& event) {
        repeat_.stop(event);
        const auto filtered = blank_.filter(event);
        if (filtered == Blank::Result::Drop) return false;
        if (filtered == Blank::Result::Control) {
            app_.control(inputAction(event));
            return true;
        }
        if (filtered == Blank::Result::Woke && event.type != SDL_WINDOWEVENT && event.type != SDL_CONTROLLERDEVICEREMOVED) return true;
        const bool down = event.type == SDL_CONTROLLERBUTTONDOWN;
        const auto button = event.cbutton.button;
        if ((down || event.type == SDL_CONTROLLERBUTTONUP) && button == SDL_CONTROLLER_BUTTON_BACK) select_ = down;
        if (event.type == SDL_CONTROLLERDEVICEREMOVED ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) select_ = false;
        if (down && select_ && button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
            picture_ = true;
            return false;
        }
        if (down && button == SDL_CONTROLLER_BUTTON_Y && app_.movable()) {
            moveHeld_ = true;
            movePress_ = event;
            return false;
        }
        // Y is down where up and down move the song. Let go without them, it opens the menu.
        if (moveHeld_) {
            if (down && (button == SDL_CONTROLLER_BUTTON_DPAD_UP || button == SDL_CONTROLLER_BUTTON_DPAD_DOWN)) {
                repeat_.start(event);
                moveUsed_ = true;
                return app_.moveSong(button == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1 : -1);
            }
            const bool up = event.type == SDL_CONTROLLERBUTTONUP && button == SDL_CONTROLLER_BUTTON_Y;
            // Any other button ends it as letting go does, and then does its own work.
            if (up || down || event.type == SDL_CONTROLLERDEVICEREMOVED ||
                (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
                const bool menu = up && !moveUsed_;
                moveHeld_ = moveUsed_ = false;
                repeat_.end();
                app_.finishMove();
                if (menu) return app_.event(movePress_);
                if (up) return true;
            }
        }
        bool pressed = false;
        const bool waits = holdB_.take(event, SDL_CONTROLLER_BUTTON_B, pressed);
        bool dirty = pressed && app_.event(holdB_.press());
        // On Now Playing only holding Y does something: it marks the song. Elsewhere Y acts at once.
        bool shortY = false;
        const bool waitsY = (!down || app_.onPlaying()) && holdY_.take(event, SDL_CONTROLLER_BUTTON_Y, shortY);
        // X tells about the song when it is let go, or asks after three seconds whether to delete it.
        if (down && button != SDL_CONTROLLER_BUTTON_X) holdX_.cancel();
        bool shortX = false;
        const bool waitsX = holdX_.take(event, SDL_CONTROLLER_BUTTON_X, shortX);
        dirty = (shortX && app_.event(holdX_.press())) || dirty;
        repeat_.start(event);
        return (waits && !pressed) || waitsY || waitsX ? dirty : app_.event(event) || dirty;
    }
    // What has been held long enough by now.
    bool held() {
        if (!app_.screen.active) return false;
        bool dirty = false;
        const auto& screen = app_.screen;
        // On Now Playing up and down choose a control, which is no list. Left and right go on only
        // along the position and the volume.
        const bool playing = screen.page == Page::Playing && screen.overlay.kind == OverlayKind::None;
        const bool volume = screen.page == Page::Settings && screen.overlay.kind == OverlayKind::None && screen.focus == VolumeRow;
        if (repeat_.due() && (repeat_.sideways() ? (playing && screen.focus == 0) || volume : !playing))
            dirty = moveHeld_ ? app_.moveSong(repeat_.press().cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1 : -1) :
                                app_.event(repeat_.press());
        if (holdB_.due()) {
            app_.showPlaying();
            dirty = true;
        }
        if (holdX_.due()) dirty = app_.askDelete() || dirty;
        if (holdY_.due() && app_.onPlaying()) {
            app_.togglePlayingFavorite();
            dirty = true;
        }
        return dirty;
    }
    int wait(int longest) const { return repeat_.wait(longest); }
    // True once after SELECT and R1: the screen is to be kept as a picture.
    bool picture() { return std::exchange(picture_, false); }

private:
    App& app_;
    Blank& blank_;
    Hold holdB_, holdX_{3000}, holdY_;
    Repeat repeat_;
    bool moveHeld_ = false, moveUsed_ = false;
    bool select_ = false, picture_ = false;
    SDL_Event movePress_{};
};

// Tells of a turn of the main loop that was long enough to be felt.
struct Turn {
    explicit Turn(bool trace) : trace(trace) {}
    ~Turn() {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begun).count();
        if (trace && ms >= 300) std::printf("SLOW %d ms\n", static_cast<int>(ms));
    }
    const bool trace;
    const Clock::time_point begun = Clock::now();
};

// Tells in the log when the music begins and ends, and which button came before, if any. Without that
// nobody can say later why it began while the device lay on the table.
class Diary {
public:
    void take(const SDL_Event& event) {
        if (event.type == SDL_CONTROLLERBUTTONDOWN) {
            const auto button = event.cbutton.button;
            const char* name = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(button));
            last_ = std::string("button ") + (button == ButtonL2 ? "L2" : button == ButtonR2 ? "R2" : name ? name : "?");
        } else if (event.type == SDL_KEYDOWN) {
            last_ = std::string("key ") + SDL_GetKeyName(event.key.keysym.sym);
        } else {
            return;
        }
        at_ = Clock::now();
    }
    void playing(bool now) {
        if (now == playing_) return;
        playing_ = now;
        char clock[16]{};
        const auto time = std::time(nullptr);
        std::strftime(clock, sizeof clock, "%H:%M:%S", std::localtime(&time));
        const double ago = std::chrono::duration<double>(Clock::now() - at_).count();
        if (last_.empty()) std::printf("Playback: %s at %s, no button before\n", now ? "begins" : "ends", clock);
        else std::printf("Playback: %s at %s, %.1f s after %s\n", now ? "begins" : "ends", clock, ago, last_.c_str());
    }
private:
    std::string last_;
    Clock::time_point at_{};
    bool playing_ = false;
};

// Until somebody presses the power button.
void sleepNow() {
    std::printf("Sleep\n");
    std::fflush(stdout);
    sync();
    // The deeper kind does not wake up on this device.
    if (!(std::ofstream("/sys/power/state") << "freeze" << std::flush)) std::printf("Sleep: the kernel refuses it\n");
}

int run(const Options& opts, Panel& panel) {
    const Libraries libraries;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    Display display;
    // The screen changes once in a second at most, which needs no graphics chip.
    const std::unique_ptr<SDL_Renderer, Destroy> renderer(SDL_CreateSoftwareRenderer(display.picture()));
    if (!renderer) throw std::runtime_error(SDL_GetError());
    std::filesystem::create_directories(opts.music);
    App app(opts);
    View view(renderer.get(), opts.font);
    Blank blank(panel);
    std::printf("Screen off: %s\n", panel.name());
    Buttons buttons(app, blank);
    Diary diary;
    bool dirty = true, black = false;
    auto touched = Clock::now(), played = touched;
    double slept = Panel::asleep();
    while (!app.quitting && !stopRequested) {
        SDL_Event event{};
        app.device.wait(blank.dark() ? 500 : buttons.wait(100));
        const Turn turn(opts.trace);
        const bool plays = app.playback.playing && !app.playback.paused;
        bool sleeps = false;
        while (app.device.next(event)) {
            if (event.type == SDL_USEREVENT) {
                switch (event.user.code) {
                case Device::VolumeUp: app.changeVolume(1); break;
                case Device::VolumeDown: app.changeVolume(-1); break;
                // While music plays the button is for the screen only.
                case Device::PowerShort:
                    if (blank.dark()) blank.light();
                    else if (plays || app.busy() || app.receiving()) blank.blank(false);
                    else sleeps = true;
                    break;
                case Device::PowerLong: app.powerOff = app.quitting = true; break;
                default: break;
                }
                if (event.user.code == Device::PowerShort) touched = Clock::now();
                dirty = true;
                continue;
            }
            if (app.screen.swapAB) swapButtons(event);
            diary.take(event);
            dirty = buttons.take(event) || dirty;
            if (event.type == SDL_CONTROLLERBUTTONDOWN) touched = Clock::now();
        }
        if (blank.due()) blank.blank(true);
        if (plays || app.busy()) played = Clock::now();
        // Forgotten on the table it would be empty the next day.
        if (blank.dark() && Clock::now() - played > std::chrono::minutes(10) && Clock::now() - touched > std::chrono::minutes(10)) sleeps = true;
        if (sleeps) {
            app.pauseNow();
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            sleepNow();
            app.device.woke();
            const double all = Panel::asleep();
            std::printf("Awake after %.0f s\n", all - slept);
            slept = all;
            blank.woke();
            touched = played = Clock::now();
            dirty = true;
        }
        if (black && !blank.dark()) touched = Clock::now();
        // Without a button for a while the screen goes dark by itself.
        if (app.screen.screenOff > 0 && !blank.dark() && Clock::now() - touched >= std::chrono::seconds(app.screen.screenOff)) {
            blank.blank(false);
            touched = Clock::now();
        }
        dirty = buttons.held() || dirty;
        dirty = app.poll() || dirty;
        panel.brightness(app.screen.brightness);
        diary.playing(app.playback.playing && !app.playback.paused);
        blank.settle();
        if (blank.dark()) {
            if (!black) {
                SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
                SDL_RenderClear(renderer.get());
                SDL_RenderPresent(renderer.get());
                display.show();
                if (opts.trace) std::printf("DARK\n");
            }
            black = dirty = true;
            continue;
        }
        if (black && opts.trace) std::printf("LIT\n");
        black = false;
        if (buttons.picture()) {
            app.beforePicture();
            view.draw(app.screen, app.playback, app.art);
            app.pictureTaken(savePicture(renderer.get(), opts.pictures));
            dirty = true;
        }
        if (!dirty) continue;
        view.draw(app.screen, app.playback, app.art);
        view.present();
        display.show();
        dirty = false;
    }
    if (app.powerOff) {
        SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
        SDL_RenderClear(renderer.get());
        SDL_RenderPresent(renderer.get());
        display.show();
        panel.off();
    }
    // Everything is written within this time. An audio driver that has died may never let go.
    alarm(20);
    return app.powerOff ? 10 : 0;
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::printf("MX5K Player, build %s\n", PLAYER_BUILD);
    std::signal(SIGPIPE, SIG_IGN);  // A browser may close its end while it is answered.
    std::signal(SIGTERM, stopSignal);
    std::signal(SIGINT, stopSignal);
    try {
        const auto opts = options(argc, argv);
        std::filesystem::create_directories(opts.data);
        Panel panel("", argc, argv);
        return run(opts, panel);
    } catch (const std::exception& error) {
        std::printf("%s\n", error.what());
        return 1;
    }
}
