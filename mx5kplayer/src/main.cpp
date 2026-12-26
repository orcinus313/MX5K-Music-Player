#include "app.hpp"
#include "blank.hpp"
#include "folders.hpp"
#include "held.hpp"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>

#include <unistd.h>

#include <csignal>
#include <cstring>
#include <ctime>
#include <stdexcept>

namespace {
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t stopRequested = 0;
void stopSignal(int) { stopRequested = 1; }
void goOnSignal(int) { ++continued; }

Options options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--trace") { o.trace = true; continue; }
        auto* value = key == "--font" ? &o.font : key == "--data" ? &o.data : key == "--games" ? &o.games :
                      key == "--music" ? &o.music : key == "--root" ? &o.root : nullptr;
        if (!value || ++i == argc) throw std::runtime_error("Usage: mx5kplayer --font <file> --data <folder> --games <folder> [--music <folder>]");
        *value = argv[i];
    }
    if (o.font.empty() || o.data.empty() || o.games.empty()) throw std::runtime_error("--font, --data and --games are needed");
    if (std::getenv("MX5KPLAYER_TRACE")) o.trace = true;
    if (const char* root = std::getenv("MX5KPLAYER_TEST_ROOT")) o.root = root;
    return o;
}
struct Libraries {
    Libraries() {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) throw std::runtime_error(SDL_GetError());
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
    void operator()(SDL_Window* window) const { SDL_DestroyWindow(window); }
    void operator()(SDL_Renderer* renderer) const { SDL_DestroyRenderer(renderer); }
};

// Keeps what is drawn as a PNG file in the folder. Not every system can do that while a port runs.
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

// True when the player is to start again with another music folder.
bool run(const Options& opts, Panel& panel) {
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    const Libraries libraries;
    SDL_StopTextInput();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    const std::unique_ptr<SDL_Window, Destroy> window(SDL_CreateWindow("MX5K Player", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                                                       640, 480, SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_ALLOW_HIGHDPI));
    if (!window) throw std::runtime_error(SDL_GetError());
    SDL_ShowCursor(SDL_DISABLE);  // Without a window system SDL draws one itself.
    // The screen changes once in a second at most, which needs no graphics chip.
    const std::unique_ptr<SDL_Renderer, Destroy> renderer(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    if (!renderer) throw std::runtime_error(SDL_GetError());
    int width = 0, height = 0;
    SDL_GetRendererOutputSize(renderer.get(), &width, &height);
    std::printf("Screen: %s, %dx%d\n", SDL_GetCurrentVideoDriver(), width, height);

    bool automatic = false;
    const auto music = opts.music.empty() ? findMusicFolder(opts.data, opts.games, automatic) : opts.music;
    std::printf("Music folder: %s%s\n", music.c_str(), automatic ? " (automatic)" : "");
    App app(opts, music, automatic);
    View view(renderer.get(), opts.font);
    Blank blank(panel);
    std::printf("Screen off: %s\n", panel.name());
    if (panel.holdsBack()) std::printf("Power saving of the system waits while music plays\n");
    Buttons buttons(app, blank);
    Triggers triggers;
    Diary diary;
    bool dirty = true, black = false;
    auto touched = Clock::now();
    double slept = Panel::asleep();
    // The display may wake up later than the player and lose what is drawn until then. So for a while
    // the picture is shown again and again.
    int again = 0;
    auto shown = Clock::now();
    int held = continued;
    auto deafUntil = shown;
    while (!app.quitting && !stopRequested) {
        SDL_Event event{};
        const bool any = SDL_WaitEventTimeout(&event, buttons.wait(100));
        const Turn turn(opts.trace);
        // The firmware had its own menu on the screen. What was pressed there has waited, and is not for the
        // player. Whoever used the menu also wants to see something now.
        if (const int now = continued; now != held) {
            held = now;
            std::printf("Player: goes on after the system has stopped it, the screen was %s\n", blank.dark() ? "dark" : "lit");
            blank.light();
            touched = Clock::now();
            deafUntil = touched + std::chrono::milliseconds(200);
            dirty = true;
        }
        if (any) {
            do {
                if (!triggers.translate(event)) continue;
                // Letting go counts even now, or a button would seem to be held on.
                if ((event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_KEYDOWN || event.type == SDL_TEXTINPUT) &&
                    Clock::now() < deafUntil) continue;
                app.pads.translate(event);
                if (app.screen.swapAB) swapButtons(event);
                diary.take(event);
                if (event.type == SDL_KEYDOWN) app.volume.look();
                dirty = buttons.take(event) || dirty;
                if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_KEYDOWN || event.type == SDL_TEXTINPUT)
                    touched = Clock::now();
            } while (SDL_PollEvent(&event));
        }
        if (blank.due() && app.screen.active) blank.blank(true);
        if (app.showsAddress()) touched = Clock::now();
        // Waking the device counts as a button, or the screen would go dark again at once.
        const double all = Panel::asleep();
        if (all - slept > 0.5) {
            std::printf("Screen: %s, then the device slept for %.0f s\n", blank.dark() ? "dark" : "lit", all - slept);
            blank.woke();
            touched = shown = Clock::now();
            again = 20;
            dirty = true;
        } else if (black && !blank.dark()) {
            touched = Clock::now();
        }
        slept = all;
        if (again > 0 && Clock::now() - shown >= std::chrono::milliseconds(500)) {
            shown = Clock::now();
            dirty = true;
            --again;
            // Each time, for a firmware may put it out again a little later: KNULLI brings back the level
            // from before the sleep, which was none if the screen was dark.
            if (panel.relight()) std::printf("Screen: the light was still out after the sleep, lit after %.1f s\n", (20 - again) * 0.5);
            if (again == 0) std::printf("Screen: %s 10 s after the sleep, level %d\n", blank.dark() ? "dark" : "lit", panel.brightness());
        }
        // Without a button for a while the screen goes dark by itself.
        if (app.screen.screenOff > 0 && app.screen.active && !blank.dark() &&
            Clock::now() - touched >= std::chrono::seconds(app.screen.screenOff)) {
            blank.blank(false);
            touched = Clock::now();
        }
        dirty = buttons.held() || dirty;
        app.volume.show(app.onPlaying() && app.screen.active && !blank.dark());
        dirty = app.poll() || dirty;
        panel.playing(app.playback.playing && !app.playback.paused);
        diary.playing(app.playback.playing && !app.playback.paused);
        blank.settle();
        if (blank.dark()) {
            if (!black) {
                SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
                SDL_RenderClear(renderer.get());
                SDL_RenderPresent(renderer.get());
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
            // The folder of the port, where log.txt is as well.
            app.pictureTaken(savePicture(renderer.get(), std::filesystem::path(opts.data).parent_path()));
            dirty = true;
        }
        if (!dirty) continue;
        view.draw(app.screen, app.playback, app.art);
        view.present();
        dirty = false;
    }
    // Everything is written within this time. An audio driver that has died may never let go.
    alarm(8);
    return app.restart;
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::printf("MX5K Player, build %s\n", PLAYER_BUILD);
    // Where PipeWire plays: work in blocks of half our own. With the whole ones it fills the 2048 frames
    // that some chips have to the brim, and cannot see any more that it runs too fast.
    setenv("PIPEWIRE_LATENCY", "512/48000", 0);
    std::signal(SIGPIPE, SIG_IGN);  // A browser may close its end while it is answered.
    std::signal(SIGTERM, stopSignal);
    std::signal(SIGINT, stopSignal);
    std::signal(SIGCONT, goOnSignal);
    try {
        const auto opts = options(argc, argv);
        std::filesystem::create_directories(opts.data);
        Panel panel(opts.root, argc, argv);
        while (run(opts, panel)) alarm(0);
    } catch (const std::exception& error) {
        std::printf("%s\n", error.what());
        return 1;
    }
    return 0;
}
