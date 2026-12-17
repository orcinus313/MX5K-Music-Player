# Phase 4D-S: ReplayGain UI startup on v37

## Diagnosis

The original Phase 4D-R AArch64 musl bundle reproduces exit by signal 11 in
QEMU user mode with Wayland, the software renderer, and no usable EGL/GLES.
In the GDB trace from the original reproduction, the path is
SW_CreateRenderer -> SDL_GetWindowSurface_REAL -> SDL_CreateWindowTexture
-> GLES2_CreateRenderer -> SDL_RecreateWindow -> Wayland_DestroyWindow.
The faulting AArch64 instruction loads through a null register at offset 128,
inside SDL 2.32.10. The SDL software renderer still reaches the GLES-backed
Wayland window texture path. This host reproduction reaches the fault before
MPD and ReplayGain initialization. The v37 crash did not yield a device
backtrace, so its precise stop location remains unverified.

Current main.cpp checks the Wayland GL library before creating the window
and reports the EGL/GLES error if that check fails. The lifetime of the GL
library extends through renderer and window destruction. The check does not
certify the compositor, a usable GL context on all devices, or GPU rendering.
init_trace.hpp, main.cpp and player.cpp report opt-in startup stages with
GKD_DAP_TRACE_INIT=1, including the MPD connection. The video, input and font
probes can run separately. Renderer creation is logged before application
workers, fonts and the first rendered frame.

## AArch64 comparison

| Item | Phase 3C v37 A / rebuilt ReplayGain v37 B | Phase 4D-R / rebuilt ReplayGain Buildroot B |
| --- | --- | --- |
| Toolchain | ROCKNIX AArch64 GCC 16.2.0 | Buildroot AArch64 GCC 15.1.0 (rebuilt B) |
| ELF interpreter | /lib/ld-linux-aarch64.so.1 | /lib/ld-musl-aarch64.so.1 |
| Runtime | Extracted v37 glibc 2.44 with dedicated libmpdclient 2.26 | Buildroot musl with its own libmpdclient 2.26 |
| SDL / image / ttf at runtime | 2.32.10 / 2.8.2 / 2.20.2 | 2.32.10 / 2.8.12 / 2.24.0 |
| Wayland client at runtime | 1.26.0 library suffix 0.26.0 | Library suffix 0.24.0 |
| EGL/GLES | v37 extraction, Mesa software for the host comparison | Present in the full Buildroot target but absent from the minimal 4D-R bundle |
| RPATH / RUNPATH | None | None |

A matches the Phase 3C-7 deployed binary byte for byte. B was built with
debug information, using the same glibc toolchain for v37 and the pinned
Buildroot toolchain for musl. Loader --list output identifies where both
resolve SDL, C/C++, Pulse and MPD dependencies. Native target libraries were
kept separate. The rebuilt files are newer than the diagnostic source. The
baseline and candidates use the same Noto Sans CJK JP fixture in the matrix.

## Host regression evidence

The corrected startup matrix passed all 17 checks. Both glibc builds drew a
first frame under host Wayland (software renderer). The rebuilt musl binary
also did so with the full Buildroot runtime. With the incomplete runtime,
the original binary received SIGSEGV and the rebuilt one returned 1 with
the EGL/GLES error before window creation. Video, input enumeration and
Japanese font probes passed. Input enumeration on the host returned zero
controllers. Dummy video and first frame passed with ReplayGain disabled and
with mock recovery enabled. In the latter case, a missing MPD socket did
not prevent drawing, no settings file was created, and the process exited
cleanly. A separate private MPD with null output confirmed initial socket
connection and stopped status in both builds. QEMU's guest MPD startup
used a private proc status stub to avoid counting QEMU's host worker thread.

The earlier screenshot run reported timeouts because capture leaves the
event loop running. The corrected matrix explicitly requests shutdown
after the expected log markers and then checks the exit code. No audio,
ReplayGain scanning, or tag writing was exercised. The AArch64 ASan build
did not link with the available SDK runtime, so no sanitizer pass is
claimed. No device coredump was retrieved in Phase 4D-R.

Evidence directory:
 /home/orcinus/GKD-Music-Player-build/phase4d-s/verified.yWXlpR

Use summary.log, mpd-startup.log, elf.log, the two resolved-library logs,
and phase4d-s.SHA256SUMS. The original GDB trace and build procedure are
gdb-symbolized.log and build-candidates.sh in the parent directory.

## Protection and later device check

The Phase 2 staged list remains at 42 files. Its cached binary diff still
hashes to b4c40cb75a6265d0d194d1a94b9ed8826faa6a21199309f914aec1a35a29d2a6.
Both Phase 4A images and both final Phase 4C images match their SHA-256
manifests. This investigation ran on the host only.

After separate authorization, use only the glibc candidate for a brief,
unmutating startup check on the known v37 SD. Verify /flash is read-only,
the candidate checksum and v37 loader resolution, available RAM, and the
existing compositor. Put the candidate, font, logs and empty test
configuration in a bounded temporary filesystem. Launch on the existing
Wayland session with tracing, no MPD socket or playback. Capture the first
failed stage or the first rendered frame. On failure retain the application
log and read existing crash metadata only. Stop the UI, confirm return to
the game UI, and unmount the temporary area. Actual v37 rendering and input
remain open until this check.
