#include "replaygain.hpp"
#include "init_trace.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <spawn.h>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (auto end = line.find('\t'); end != std::string::npos; end = line.find('\t', start)) {
        out.push_back(line.substr(start, end - start));
        start = end + 1;
    }
    out.push_back(line.substr(start));
    return out;
}

void writeSelection(const std::filesystem::path& path, const std::vector<std::string>& files) {
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << '[';
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i) out << ',';
        out.put('"');
        for (const unsigned char c : files[i]) {
            if (c < 32 || c == 127) throw std::runtime_error("制御文字を含むパスは解析できません");
            if (c == '"' || c == '\\') out.put('\\');
            out.put(static_cast<char>(c));
        }
        out.put('"');
    }
    out << ']';
    out.close();
}
}

ReplayGain::ReplayGain(std::string worker, std::string root, std::string state, std::string socket, bool trace)
    : worker_(std::move(worker)), root_(std::move(root)), state_(std::move(state)),
      socket_(std::move(socket)), trace_(trace) {
    InitStage stage("replaygain-state");
    if (!enabled()) { stage.finish("disabled"); return; }
    if (mkdir(state_.c_str(), 0700) < 0 && errno != EEXIST)
        throw std::runtime_error("ReplayGainの作業領域を作成できません");
    struct stat info {};
    if (lstat(state_.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
        (info.st_mode & 0077))
        throw std::runtime_error("ReplayGainの作業領域には所有者専用のディレクトリが必要です");
    try {
        spawn("recover");
        recovering_ = true;
        stage.finish("recovery-started");
    } catch (const std::exception& error) {
        summary_ = error.what();
    }
}

ReplayGain::~ReplayGain() {
    if (pid_ > 0) {
        kill(-pid_, SIGTERM);
        // The worker also monitors its parent. Its journal is independent of the UI.
        if (pipe_ >= 0) ::close(pipe_);
    } else discardJob();
}

void ReplayGain::spawn(const char* verb) {
    if (pid_ > 0) throw std::runtime_error("ReplayGainはすでに実行中です");
    std::vector<std::string> args{worker_, verb, "--root", root_, "--state", state_, "--socket", socket_,
                                  "--parent", std::to_string(getpid()), "--nice", std::to_string(nice_)};
    if (!job_.empty()) {
        args.insert(args.end(), {"--request", (job_ / "request.json").string(), "--album", group_ ? "1" : "0"});
    }
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    int pipe[2];
    if (pipe2(pipe, O_CLOEXEC) < 0) throw std::runtime_error("ReplayGainの通信路を開けません");
    const int flags = fcntl(pipe[0], F_GETFL);
    if (flags < 0 || fcntl(pipe[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        ::close(pipe[0]); ::close(pipe[1]);
        throw std::runtime_error("ReplayGainの通信路を設定できません");
    }
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    const int actionsInit = posix_spawn_file_actions_init(&actions);
    const int attrInit = posix_spawnattr_init(&attr);
    int error = actionsInit ? actionsInit : attrInit;
    if (!error) error = posix_spawn_file_actions_adddup2(&actions, pipe[1], STDOUT_FILENO);
    if (!error) error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    if (!error) error = posix_spawnattr_setpgroup(&attr, 0);
    if (!error) error = posix_spawn(&pid_, worker_.c_str(), &actions, &attr, argv.data(), environ);
    if (!actionsInit) posix_spawn_file_actions_destroy(&actions);
    if (!attrInit) posix_spawnattr_destroy(&attr);
    ::close(pipe[1]);
    if (error) {
        ::close(pipe[0]);
        pid_ = -1;
        throw std::runtime_error("ReplayGainワーカーを起動できません");
    }
    pipe_ = pipe[0];
    complete_ = false;
    buffer_.clear();
}

void ReplayGain::discardJob() {
    if (job_.empty()) return;
    std::error_code error;
    std::filesystem::remove(job_ / "request.json", error);
    std::filesystem::remove(job_ / "plan.json", error);
    std::filesystem::remove(job_, error);
    job_.clear();
}

void ReplayGain::open(Overlay& overlay, const std::string& title, const std::vector<std::string>& files, bool group) {
    discardJob();
    selection_ = files;
    group_ = group;
    title_ = title;
    eligible_ = 0;
    rows_.clear();
    errors_.clear();
    stage_ = Stage::Confirm;
    focus_ = 0;
    status_.clear();
    redraw(overlay);
}

void ReplayGain::close(Overlay& overlay) {
    discardJob();
    stage_ = Stage::Closed;
    overlay = {};
}

bool ReplayGain::input(Overlay& overlay, Action action) {
    if (action == Action::Back) {
        if (stage_ == Stage::Scanning && pid_ > 0) {
            kill(-pid_, SIGTERM);
            status_ = "解析を中断しています";
        } else if (stage_ == Stage::ConfirmSave) {
            stage_ = Stage::Preview;
            focus_ = 0;
        } else if (stage_ != Stage::Saving && stage_ != Stage::Scanning) {
            close(overlay);
            return true;
        } else return false;
    } else if ((action == Action::Left || action == Action::Right) && stage_ == Stage::Confirm) {
        nice_ = std::clamp(nice_ + (action == Action::Left ? -5 : 5), 0, 19);
    } else if ((action == Action::Up || action == Action::Down) && overlay.items.size() > 1) {
        focus_ = std::clamp(focus_ + (action == Action::Down ? 1 : -1), 0,
                            static_cast<int>(overlay.items.size()) - 1);
    } else if (action == Action::Confirm) {
        try {
            if (stage_ == Stage::Confirm) {
                if (recovering_) return false;
                std::string pattern = state_ + "/job-XXXXXX";
                if (!mkdtemp(pattern.data())) throw std::runtime_error("解析作業を準備できません");
                job_ = pattern;
                writeSelection(job_ / "request.json", selection_);
                spawn("scan");
                status_ = "解析を開始しています";
                stage_ = Stage::Scanning;
            } else if (stage_ == Stage::Preview && eligible_ && focus_ == 0) {
                stage_ = Stage::ConfirmSave;
                focus_ = 0;
            } else if (stage_ == Stage::ConfirmSave) {
                if (focus_ == 0) stage_ = Stage::Preview;
                else {
                    errors_.clear();
                    spawn("save");
                    stage_ = Stage::Saving;
                    status_ = "各曲を検証してから置き換えます";
                }
                focus_ = 0;
            } else if (stage_ == Stage::Result && focus_ == 0) {
                close(overlay);
                return true;
            } else return false;
        } catch (const std::exception& error) {
            errors_.push_back(error.what());
            stage_ = Stage::Result;
            status_ = "開始できませんでした";
            focus_ = 0;
        }
    } else return false;
    redraw(overlay);
    return true;
}

void ReplayGain::message(const std::string& line) {
    const auto f = fields(line);
    if (f[0] == "P" && f.size() == 4) status_ = f[3] + "  " + f[1] + " / " + f[2] + " 曲";
    if (f[0] == "R" && f.size() == 8) rows_.push_back({f[1], f[2], f[3], f[4], f[5], f[6], f[7]});
    if (f[0] == "D" && f.size() == 3) {
        eligible_ = static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 10));
        status_ = f[1] + " 曲を書き込み可能";
        complete_ = true;
    }
    if (f[0] == "S" && f.size() == 4) {
        status_ = "タグ保存 " + f[1] + " 曲  保存失敗 " + f[2] + " 曲  MPD再読込要求失敗 " + f[3] + " 曲";
        complete_ = true;
    }
    if (f[0] == "E" && f.size() == 3) errors_.push_back(f[1] + " — " + f[2]);
    if (f[0] == "X" && f.size() == 2) errors_.push_back(f[1]);
    if (f[0] == "V" && f.size() == 2) {
        if (f[1] != "0") summary_ = "未完了のReplayGain保存 " + f[1] + " 件。確認まで保存不可";
        complete_ = true;
    }
    if (trace_ && f[0] != "R") std::cout << "REPLAYGAIN " << line << '\n';
}

bool ReplayGain::poll(Overlay& overlay, std::string& notice) {
    if (pid_ <= 0) return false;
    char data[8192];
    bool changed = false;
    auto drain = [&] {
        for (int batch = 0; batch < 8; ++batch) {
            const auto bytes = read(pipe_, data, sizeof(data));
            if (bytes <= 0) break;
            changed = true;
            buffer_.append(data, static_cast<std::size_t>(bytes));
            std::size_t from = 0;
            for (auto end = buffer_.find('\n'); end != std::string::npos; end = buffer_.find('\n', from)) {
                message(buffer_.substr(from, end - from));
                from = end + 1;
            }
            buffer_.erase(0, from);
        }
    };
    drain();
    int status = 0;
    if (waitpid(pid_, &status, WNOHANG) == pid_) {
        drain();
        ::close(pipe_);
        pipe_ = -1;
        pid_ = -1;
        const bool success = WIFEXITED(status) && WEXITSTATUS(status) == 0 && complete_;
        if (recovering_) {
            recovering_ = false;
            if (!success) summary_ = "未完了のReplayGain保存の確認に失敗しました";
            if (!summary_.empty()) notice = summary_;
        } else {
            stage_ = success && stage_ == Stage::Scanning ? Stage::Preview : Stage::Result;
            if (!success) status_ = "処理が完了しませんでした";
            focus_ = 0;
        }
        changed = true;
    }
    if (changed && stage_ != Stage::Closed) redraw(overlay);
    return changed;
}

void ReplayGain::redraw(Overlay& overlay) {
    overlay = {};
    overlay.kind = OverlayKind::ReplayGain;
    overlay.title = "ReplayGain  ／  " + title_;
    overlay.warning = status_;
    overlay.focus = focus_;
    switch (stage_) {
    case Stage::Confirm:
        overlay.warning = std::to_string(selection_.size()) + " 曲  ／  " +
                          (group_ ? "フォルダごとにアルバム値を計算" : "トラック値を計算");
        overlay.items = {recovering_ ? "未完了の保存を確認中" : "解析を開始する"};
        overlay.value = "← → 解析のCPU優先度を調整 (" + std::to_string(nice_) + "、大きいほど低優先)";
        if (!selection_.empty()) overlay.composition = selection_.front();
        break;
    case Stage::Scanning:
        overlay.items = {"解析中  ／  戻るボタンで中断"};
        break;
    case Stage::Preview:
        if (eligible_) overlay.items.emplace_back("タグ保存の確認へ");
        for (const auto& row : rows_) overlay.items.push_back(row.uri);
        if (focus_ >= (eligible_ ? 1 : 0) &&
            static_cast<std::size_t>(focus_ - (eligible_ ? 1 : 0)) < rows_.size()) {
            const auto& row = rows_[focus_ - (eligible_ ? 1 : 0)];
            overlay.value = "Track " + row.trackGain + " dB / Peak " + row.trackPeak +
                            "    Album " + row.albumGain + " dB / Peak " + row.albumPeak;
            overlay.composition = (row.existing.empty() ? "既存タグ —" : "既存タグ " + row.existing) +
                                  (row.problem.empty() ? "" : "  ／  " + row.problem);
        }
        break;
    case Stage::ConfirmSave:
        overlay.warning = std::to_string(eligible_) + " 曲にタグを書き込みます";
        overlay.items = {"プレビューに戻る", "確認してタグを保存"};
        overlay.value = "既存タグは保護します。再生を停止してキューを空にしてください。";
        break;
    case Stage::Saving:
        overlay.items = {"タグを保存中"};
        break;
    case Stage::Result:
        overlay.items = {"閉じる"};
        overlay.items.insert(overlay.items.end(), errors_.begin(), errors_.end());
        if (focus_ > 0 && static_cast<std::size_t>(focus_) <= errors_.size())
            overlay.composition = errors_[focus_ - 1];
        break;
    case Stage::Closed: break;
    }
}
