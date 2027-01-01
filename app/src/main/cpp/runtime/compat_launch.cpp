#include "compat_launch.h"
#include "session_guard.h"
#include "executable_format.h"
#include "init/preflight.h"
#include "launch.h"
#include "../common/path_checks.h"
#include "../logging/native_log.h"

#include <sys/syscall.h>
#include <atomic>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" void Vexa_ReportGuestExit(int status); // launch.cpp

namespace {
using Vexa::Common::Code;
using Vexa::Common::Phase;
using Vexa::Common::Result;
using Vexa::Runtime::ExecutableFormat;
std::atomic<bool> standalone{false};
// Raw syscall: FEX forks with a raw clone, so bionic's cached getpid would still name the parent.
const long runtimeProcess = ::syscall(SYS_getpid);
std::mutex sessionMutex;
pid_t sessionPid = -1;
std::string sessionToken;
std::atomic<bool> sessionCancelled{false};

std::string Value(const std::vector<std::string> &env, const std::string &key) {
    const auto prefix = key + "=";
    for (auto it = env.rbegin(); it != env.rend(); ++it)
        if (it->compare(0, prefix.size(), prefix) == 0) return it->substr(prefix.size());
    return {};
}
void Set(std::vector<std::string> &env, const std::string &key, const std::string &value) {
    const auto prefix = key + "=";
    for (auto it = env.begin(); it != env.end();)
        if (it->compare(0, prefix.size(), prefix) == 0) it = env.erase(it);
        else ++it;
    env.push_back(prefix + value);
}
std::string GuestPath(const std::string &rootfs, const std::string &path) {
    // Rootfs-visible /usr etc. and app-private absolute paths are both accepted.
    if (path.empty()) return {};
    if (path.front() != '/') return path;
    const auto candidate = rootfs + path;
    if (Vexa::Common::IsReadableFile(candidate) || Vexa::Common::IsReadableDir(candidate))
        return candidate;
    return path;
}
Result Failure(Code code, std::string reason, std::string detail = {}) {
    return Result::Failure(code, Phase::Preflight, std::move(reason), std::move(detail));
}
bool Digits(const std::string &s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
}
std::string NewToken() {
    unsigned char bytes[16];
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const auto count = read(fd, bytes, sizeof(bytes));
    close(fd);
    if (count != sizeof(bytes)) return {};
    std::string token;
    for (const auto byte : bytes) {
        token += "0123456789abcdef"[byte >> 4];
        token += "0123456789abcdef"[byte & 15];
    }
    return token;
}
void SignalSession(pid_t leader, const std::string &token, int signal) {
    // Wine's daemonised wineserver can leave the process group. An inherited,
    // random per-session tag identifies those processes without killing other games.
    if (leader > 1) kill(-leader, signal);
    vexa_signal_session_members(token.c_str(), signal);
}

struct SessionGuard {
    VexaSessionGuard guard{-1, -1};
    ~SessionGuard() { vexa_close_session_guard(&guard); }
    SessionGuard() = default;
    SessionGuard(const SessionGuard &) = delete;
    SessionGuard &operator=(const SessionGuard &) = delete;
};

struct Step {
    std::vector<std::string> command;
    bool required; // its exit code decides the session's result
    std::function<Result()> before{};
    std::function<void()> after{};
};

// Runs the steps one after another in a process group of their own and, whatever happened, ends
// every process that carries the session's token. With a log directory their output goes to the
// files the app shows; FEX's loader does that for its own programs.
Result RunSession(JNIEnv *jni, const std::string &loader, const std::string &token, std::vector<std::string> env,
                  const std::vector<Step> &steps, const std::string &data, const std::string &logs = {}) {
    SessionGuard guardian;
    const int guardError = vexa_start_session_guard(loader.c_str(), token.c_str(), &guardian.guard);
    if (guardError)
        return Failure(Code::CompatibilitySpawnFailed, "Cannot start compatibility session guard", strerror(guardError));
    struct Cleanup {
        const std::string &token;
        ~Cleanup() {
            std::lock_guard<std::mutex> lock(sessionMutex);
            SignalSession(-1, token, SIGKILL);
            sessionPid = -1; sessionToken.clear();
        }
    };
    {
        std::lock_guard<std::mutex> lock(sessionMutex);
        if (!sessionToken.empty()) return Failure(Code::AlreadyStarted, "Compatibility session already active");
        sessionToken = token;
    }
    Cleanup cleanup{token};
    std::vector<char *> envp;
    for (auto &entry : env) envp.push_back(entry.data());
    envp.push_back(nullptr);
    for (const auto &step : steps) {
        if (step.before)
            if (auto result = step.before(); !result.Ok()) return result;
        std::vector<char *> argv;
        for (const auto &entry : step.command) argv.push_back(const_cast<char *>(entry.c_str()));
        argv.push_back(nullptr);
        posix_spawnattr_t attr;
        int error = posix_spawnattr_init(&attr);
        if (error) return Failure(Code::CompatibilitySpawnFailed, "Cannot initialise spawn attributes", strerror(error));
        error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
        if (!error) error = posix_spawnattr_setpgroup(&attr, 0);
        if (error) { posix_spawnattr_destroy(&attr); return Failure(Code::CompatibilitySpawnFailed, "Cannot isolate Proton process group", strerror(error)); }
        posix_spawn_file_actions_t files;
        posix_spawn_file_actions_init(&files);
        posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        for (const auto &[descriptor, name] : {std::pair{STDOUT_FILENO, "/guest_stdout.log"}, std::pair{STDERR_FILENO, "/fex_stderr.log"}})
            posix_spawn_file_actions_addopen(&files, descriptor, (logs + name).c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        pid_t pid = -1;
        {
            // Publish PID atomically with spawn so Stop cannot miss a just-created child.
            std::lock_guard<std::mutex> lock(sessionMutex);
            if (sessionCancelled.load()) { posix_spawnattr_destroy(&attr); posix_spawn_file_actions_destroy(&files); return Failure(Code::CompatibilitySpawnFailed, "Compatibility launch cancelled"); }
            error = posix_spawn(&pid, argv[0], logs.empty() ? nullptr : &files, &attr, argv.data(), envp.data());
            if (!error) sessionPid = pid;
        }
        posix_spawnattr_destroy(&attr);
        posix_spawn_file_actions_destroy(&files);
        if (error) return Failure(Code::CompatibilitySpawnFailed, "Cannot spawn Proton process", strerror(error));
        VEXA_LOGI(jni, "PROTON", "Separate Proton session started", Vexa::Log::AddFields({
            Vexa::Log::F("pid", pid), Vexa::Log::F("guardPid", guardian.guard.pid),
            Vexa::Log::F("program", step.command.back()), Vexa::Log::F("compatdata", data)}).c_str());
        int status = 0;
        pid_t waited;
        do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
        const int waitError = errno;
        {
            std::lock_guard<std::mutex> lock(sessionMutex);
            sessionPid = -1;
        }
        if (waited < 0) return Failure(Code::CompatibilitySpawnFailed, "Cannot wait for Proton process", strerror(waitError));
        const int exit = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (exit != 0 && step.required) return Failure(Code::CompatibilityGuestFailed, "Proton session failed", "exit=" + std::to_string(exit));
        if (exit == 0 && step.after) step.after();
    }
    // Every required step ended well; without this the app reports the initial "internal error".
    Vexa_ReportGuestExit(0);
    return Result::Success(Phase::Execute);
}

// Puts libraries of ours into the prefix, where Windows programs find them.
Result InstallModules(const std::string &runtime, const std::string &prefix, const std::vector<std::pair<std::string, std::string>> &directories) {
    namespace fs = std::filesystem;
    for (const auto &[source, target] : directories) {
        std::error_code ec;
        const fs::path directory = prefix + "/drive_c/windows/" + target;
        fs::create_directories(directory, ec);
        for (const auto &entry : fs::directory_iterator(runtime + "/" + source, ec)) {
            if (entry.path().extension() != ".dll") continue;
            const auto installed = directory / entry.path().filename();
            std::error_code ignored;
            // wineboot may write Wine's own file over ours, so look at the file instead of a stamp.
            if (fs::file_size(installed, ignored) == entry.file_size(ignored) &&
                fs::last_write_time(installed, ignored) >= entry.last_write_time(ignored) && !fs::is_symlink(installed)) continue;
            const auto temporary = installed.string() + ".vexa-new";
            fs::copy_file(entry.path(), temporary, fs::copy_options::overwrite_existing, ec);
            if (!ec) fs::rename(temporary, installed, ec);
            if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot put a library into the prefix", installed.string() + ": " + ec.message());
        }
    }
    return Result::Success(Phase::Preflight);
}

Result RunProton(JNIEnv *jni, const Vexa::Common::Paths &paths,
                 std::vector<std::string> env, const std::vector<std::string> &args) {
    auto proton = Value(env, "VEXA_PROTON_PATH");
    auto client = Value(env, "VEXA_STEAM_CLIENT_PATH");
    auto appId = Value(env, "SteamAppId");
    auto compatId = Value(env, "VEXA_COMPAT_ID");
    const bool epic = !Value(env, "VEXA_EPIC_APP").empty();
    if (epic) {
        if (compatId.size() != 37 || compatId.compare(0, 5, "epic-") != 0 ||
            compatId.find_first_not_of("0123456789abcdef", 5) != std::string::npos)
            return Failure(Code::BadCompatibilityConfig, "Epic launch needs a valid store-specific compatibility identity");
        appId = "0"; // Proton bookkeeping only; never a fabricated Steam entitlement.
        Set(env, "SteamAppId", appId);
    } else {
        if (!Digits(appId) || appId.find_first_not_of('0') == std::string::npos)
            return Failure(Code::BadCompatibilityConfig, "Steam PE launch needs a nonzero numeric SteamAppId");
        compatId = appId;
    }
    if (proton.empty() || proton.front() != '/' || client.empty() || client.front() != '/')
        return Failure(Code::BadCompatibilityConfig, "Set absolute VEXA_PROTON_PATH and VEXA_STEAM_CLIENT_PATH");
    auto compatRootfs = Value(env, "VEXA_PROTON_ROOTFS");
    if (compatRootfs.empty()) compatRootfs = paths.rootfs;
    if (compatRootfs.front() != '/' || !Vexa::Common::IsReadableDir(compatRootfs))
        return Failure(Code::BadCompatibilityConfig, "Proton rootfs must be an installed absolute directory", compatRootfs);
    proton = GuestPath(compatRootfs, proton);
    client = GuestPath(compatRootfs, client);
    if (!Vexa::Common::IsReadableFile(proton + "/proton") ||
        !Vexa::Common::IsReadableFile(proton + "/filelock.py") ||
        !Vexa::Common::IsReadableFile(proton + "/version") ||
        Vexa::Runtime::DetectExecutableFormat(proton + "/files/bin/wineserver") != ExecutableFormat::Elf64 ||
        (Vexa::Runtime::DetectExecutableFormat(proton + "/files/bin/wine64") != ExecutableFormat::Elf64 &&
         Vexa::Runtime::DetectExecutableFormat(proton + "/files/bin/wine") != ExecutableFormat::Elf64))
        return Failure(Code::BadCompatibilityConfig, "Full x86_64 Proton files/ distribution missing or invalid", proton);
    // Android Steamworks binaries and JavaSteam account data cannot replace a
    // genuine Linux Steam client installation used by Proton's prefix setup.
    if (!Vexa::Common::IsReadableFile(client + "/linux64/steamclient.so"))
        return Failure(Code::BadCompatibilityConfig, "Linux Steam client linux64/steamclient.so missing", client);
    auto python = Value(env, "VEXA_PROTON_PYTHON");
    if (python.empty()) python = "/usr/bin/python3";
    python = GuestPath(compatRootfs, python);
    if (Vexa::Runtime::DetectExecutableFormat(python) != ExecutableFormat::Elf64)
        return Failure(Code::BadCompatibilityConfig, "Guest x86_64 Python3 missing or wrong architecture", python);
    auto script = Value(env, "VEXA_PROTON_SESSION_SCRIPT");
    if (script.empty()) script = "/opt/vexa/proton_session.py";
    script = GuestPath(paths.rootfs, script);
    if (!Vexa::Common::IsReadableFile(script))
        return Failure(Code::BadCompatibilityConfig, "Proton session script missing", script);
    const auto backend = Value(env, "VEXA_PROTON_DISPLAY_BACKEND");
    if (backend != "headless" && (backend != "external-x11" || Value(env, "DISPLAY").empty()))
        return Failure(Code::CompatibilityDisplayUnavailable,
                       "Separate Wine processes require a display transport",
                       "Configure external-x11 with a real X server/WSI, or headless for non-GUI probes. The in-process fake X11/Android Surface is not transferable.");
    const auto loader = Value(env, "VEXA_REEXEC");
    if (!Vexa::Common::IsExecutable(loader))
        return Failure(Code::BadCompatibilityConfig, "VEXA_REEXEC trampoline unavailable", loader);
    auto dataRoot = Value(env, "VEXA_COMPAT_DATA_ROOT");
    if (dataRoot.empty()) dataRoot = std::filesystem::path(paths.rootfs).parent_path().string() + "/compatdata";
    if (dataRoot.front() != '/')
        return Failure(Code::BadCompatibilityConfig, "VEXA_COMPAT_DATA_ROOT must be absolute");
    std::error_code ec;
    const auto data = dataRoot + "/" + compatId;
    std::filesystem::create_directories(data, ec);
    if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create persistent per-game compatdata", ec.message());
    // Linux Wine hardcodes /tmp/.wine-UID and ignores TMPDIR. The scoped
    // FEX Proton hooks map its mkdir/chdir into this private rootfs directory;
    // Wine binds/connects the socket by a relative name after chdir.
    const auto wineTmp = compatRootfs + "/tmp";
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(wineTmp, ec)))
        return Failure(Code::BadCompatibilityConfig, "Wine rootfs tmp must be a private directory, not a symlink", wineTmp);
    ec.clear();
    std::filesystem::create_directories(wineTmp, ec);
    if (ec || chmod(wineTmp.c_str(), 0700) != 0)
        return Failure(Code::BadCompatibilityConfig, "Cannot create private rootfs tmp for Wine", wineTmp);
    // Android has no /dev/shm mount. The scoped FEX POSIX-shm path hooks
    // share these files across Wine processes, including ESYNC's wineserver.
    const auto wineDev = compatRootfs + "/dev";
    const auto wineShm = wineDev + "/shm";
    for (const auto &directory : {wineDev, wineShm}) {
        ec.clear();
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(directory, ec)))
            return Failure(Code::BadCompatibilityConfig, "Wine shared-memory path must not be a symlink", directory);
        ec.clear();
        std::filesystem::create_directories(directory, ec);
        if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create Wine shared-memory directory", directory + ": " + ec.message());
    }
    if (chmod(wineShm.c_str(), 0700) != 0)
        return Failure(Code::BadCompatibilityConfig, "Cannot secure Wine shared-memory directory", wineShm);
    // Python and other helpers honor TMPDIR directly.
    if (Value(env, "TMPDIR").empty()) {
        const auto temporary = std::filesystem::path(paths.rootfs).parent_path().string() + "/wtmp";
        std::filesystem::create_directories(temporary, ec);
        if (ec || chmod(temporary.c_str(), 0700) != 0)
            return Failure(Code::BadCompatibilityConfig, "Cannot create private Wine temporary directory", temporary);
        Set(env, "TMPDIR", temporary);
    }
    const auto token = NewToken();
    if (token.empty()) return Failure(Code::InternalError, "Cannot create compatibility session token");
    Set(env, "STEAM_COMPAT_DATA_PATH", data);
    Set(env, "STEAM_COMPAT_CLIENT_INSTALL_PATH", client);
    Set(env, "STEAM_COMPAT_INSTALL_PATH", paths.workingDir);
    if (Value(env, "SteamGameId").empty()) Set(env, "SteamGameId", appId);
    if (Value(env, "PATH").empty()) Set(env, "PATH", "/usr/local/bin:/usr/bin:/bin");
    if (Value(env, "HOME").empty()) {
        std::filesystem::create_directories(dataRoot + "/home", ec);
        if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create Proton HOME", ec.message());
        Set(env, "HOME", dataRoot + "/home");
    }
    {
        const auto home = Value(env, "HOME");
        if (home.empty() || home.front() != '/')
            return Failure(Code::BadCompatibilityConfig, "Proton HOME must be an absolute directory", home);
        const auto homeSteam = home + "/.steam";
        ec.clear();
        std::filesystem::create_directories(homeSteam, ec);
        if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create Proton Steam home", ec.message());
        auto ensureSdkLink = [&](const char *name, const std::string &target) -> Result {
            const auto link = homeSteam + "/" + name;
            ec.clear();
            const auto status = std::filesystem::symlink_status(link, ec);
            if (ec && ec != std::errc::no_such_file_or_directory)
                return Failure(Code::BadCompatibilityConfig, "Cannot inspect Steam SDK link", link + ": " + ec.message());
            ec.clear();
            if (std::filesystem::exists(status)) {
                if (!std::filesystem::is_symlink(status))
                    return Failure(Code::BadCompatibilityConfig, "Steam SDK link path is occupied", link);
                const auto previous = std::filesystem::read_symlink(link, ec);
                if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot read Steam SDK link", link + ": " + ec.message());
                if (previous == std::filesystem::path(target)) return Result::Success(Phase::Preflight);
                std::filesystem::remove(link, ec);
                if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot replace Steam SDK link", link + ": " + ec.message());
            }
            std::filesystem::create_directory_symlink(target, link, ec);
            if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create Steam SDK link", link + ": " + ec.message());
            return Result::Success(Phase::Preflight);
        };
        auto sdkResult = ensureSdkLink("sdk64", client + "/linux64");
        if (!sdkResult.Ok()) return sdkResult;
        if (Vexa::Common::IsReadableDir(client + "/linux32")) {
            sdkResult = ensureSdkLink("sdk32", client + "/linux32");
            if (!sdkResult.Ok()) return sdkResult;
        }
        const auto machineId = compatRootfs + "/etc/machine-id";
        if (!Vexa::Common::IsReadableFile(machineId)) {
            std::filesystem::create_directories(compatRootfs + "/etc", ec);
            std::ofstream out(machineId, std::ios::binary | std::ios::trunc);
            if (out) out << "0123456789abcdef0123456789abcdef\n";
        }
    }
    Set(env, "VEXA_COMPAT_SESSION", token);
    if (backend == "headless") Set(env, "VEXA_HEADLESS", "1");
    Set(env, "VEXA_ROOTFS", compatRootfs);
    Set(env, "VEXA_THUNK_HOST", paths.thunkHost);
    Set(env, "VEXA_THUNK_GUEST", paths.thunkGuest);
    Set(env, "VEXA_WORKDIR", paths.workingDir);
    Set(env, "VEXA_ARTIFACTS", paths.artifactDir);
    Set(env, "PROTON_LOG_DIR", paths.artifactDir);
    Set(env, "VEXA_PROTON_PATH", proton);
    // These variables belong to the x86 guest, not Bionic's native linker.
    // The trampoline restores them only in the emulated environment.
    for (const auto &key : {std::string("LD_PRELOAD"), std::string("LD_LIBRARY_PATH")}) {
        const auto prefix = key + "=";
        bool present = false;
        for (const auto &entry : env) if (entry.compare(0, prefix.size(), prefix) == 0) present = true;
        const auto value = Value(env, key);
        const auto transfer = "VEXA_GUEST_" + key;
        for (auto it = env.begin(); it != env.end();)
            if (it->compare(0, prefix.size(), prefix) == 0 || it->compare(0, transfer.size() + 1, transfer + "=") == 0) it = env.erase(it);
            else ++it;
        if (present) Set(env, transfer, value);
    }
    std::vector<std::string> command{loader, "--vexa-start", python, script, proton, paths.executable};
    command.insert(command.end(), args.begin(), args.end());
    return RunSession(jni, loader, token, env, {{command, true}}, data);
}

// Proton VEXA: native ARM64 Wine. Nothing here runs in the emulator except the game's own x86 code,
// which Wine hands to our FEX modules. The environment is made by x11/ProtonVexa.kt.
Result RunProtonVexa(JNIEnv *jni, const Vexa::Common::Paths &paths,
                     std::vector<std::string> env, const std::vector<std::string> &args) {
    namespace fs = std::filesystem;
    const auto runtime = Value(env, "VEXA_WINE_ROOT");
    const auto prefix = Value(env, "WINEPREFIX");
    const auto loader = Value(env, "VEXA_REEXEC");
    std::error_code ec;
    const auto wine = fs::canonical(runtime + "/bin/wine", ec).string();
    if (runtime.empty() || ec || !Vexa::Common::IsReadableFile(runtime + "/bin/wineserver"))
        return Failure(Code::BadCompatibilityConfig, "The ARM64 Proton is not installed", runtime);
    if (prefix.empty() || prefix.front() != '/')
        return Failure(Code::BadCompatibilityConfig, "The ARM64 Proton needs a prefix of its own", prefix);
    if (!Vexa::Common::IsExecutable(loader))
        return Failure(Code::BadCompatibilityConfig, "VEXA_REEXEC trampoline unavailable", loader);
    const auto token = NewToken();
    if (token.empty()) return Failure(Code::InternalError, "Cannot create compatibility session token");
    Set(env, "VEXA_COMPAT_SESSION", token);
    Set(env, "VEXA_ARTIFACTS", paths.artifactDir);

    // Files in app data may not be executed directly; the system's linker loads them instead. Wine's
    // own starts take the same way through protonvexa/exec_bridge.c.
    const std::string linker = "/system/bin/linker64", server = runtime + "/bin/wineserver";
    std::vector<Step> steps;
    // The prefix belongs to one Wine version: wineboot makes it, and brings it up to date after the
    // runtime changed.
    const auto stamp = prefix + "/.vexa-runtime", version = Value(env, "VEXA_WINE_VERSION");
    std::string installed;
    std::ifstream(stamp) >> installed;
    if (installed != version || !Vexa::Common::IsReadableFile(prefix + "/system.reg")) {
        if (installed.empty()) {
            // Never finished: Wine cannot complete a half-made Windows directory. Saves are not in it.
            for (const char *part : {"/system.reg", "/user.reg", "/userdef.reg", "/.update-timestamp", "/drive_c/windows"})
                fs::remove_all(prefix + part, ec);
        }
        steps.push_back({{linker, wine, "wineboot", "--update"}, true});
        // 32-bit helpers run during the setup already and need the emulator.
        steps.back().before = [runtime, prefix] { return InstallModules(runtime, prefix, {{"fex", "system32"}}); };
        steps.push_back({{linker, server, "-w"}, false});
        steps.back().after = [stamp, version] { std::ofstream(stamp, std::ios::trunc) << version << '\n'; };
    }
    fs::create_directories(prefix + "/drive_c", ec);
    if (!ec) fs::create_directories(prefix + "/dosdevices", ec);
    if (ec) return Failure(Code::BadCompatibilityConfig, "Cannot create the Wine prefix", ec.message());
    // Wine leaves existing drives alone. Its own choice for Z: on Android is not the file system's
    // root, and the game is started by its Unix path, which Wine cannot use without that drive.
    for (const auto &[drive, target] : {std::pair{"/dosdevices/c:", "../drive_c"}, std::pair{"/dosdevices/z:", "/"}}) {
        if (fs::exists(prefix + drive, ec)) continue;
        fs::remove(prefix + drive, ec);
        fs::create_directory_symlink(target, prefix + drive, ec);
    }
    std::vector<std::string> game{linker, wine, paths.executable};
    game.insert(game.end(), args.begin(), args.end());
    steps.push_back({game, true});
    // x86-64 and ARM64 programs share system32; 32-bit ones see syswow64.
    steps.back().before = [runtime, prefix] {
        return InstallModules(runtime, prefix, {{"fex", "system32"}, {"dxvk/arm64ec", "system32"}, {"dxvk/i386", "syswow64"}});
    };
    // A launcher may end while the game it started goes on.
    steps.push_back({{linker, server, "-w"}, false});
    return RunSession(jni, loader, token, env, steps, prefix, paths.artifactDir);
}
}

namespace Vexa::Runtime {
void SetStandaloneLoader() { standalone.store(true); }
void StopCompatibilitySession() {
    // Worker processes are single-use; a stop permanently cancels a pending spawn.
    sessionCancelled.store(true);
    std::lock_guard<std::mutex> lock(sessionMutex);
    SignalSession(sessionPid, sessionToken, SIGKILL);
}
Result LaunchGuest(JNIEnv *env, Vexa::Common::Paths paths,
                   std::vector<std::string> environment, std::vector<std::string> arguments) {
    if (paths.execFd == -1) paths.executable = GuestPath(paths.rootfs, paths.executable);
    if (!paths.executable.empty() && paths.executable.front() != '/')
        paths.executable = (std::filesystem::path(paths.workingDir) / paths.executable).lexically_normal().string();
    const auto format = DetectExecutableFormat(paths.executable);
    VEXA_LOGI(env, "BOOT", "Executable format selected", Vexa::Log::AddFields({
        Vexa::Log::F("path", paths.executable), Vexa::Log::F("format", ExecutableFormatName(format))}).c_str());
    auto preflight = RunPreflight(paths);
    if (!preflight.Ok()) return preflight;
    if (format == ExecutableFormat::Pe32 || format == ExecutableFormat::Pe64)
        return Value(environment, "VEXA_PROTON_RUNTIME") == "arm64"
            ? RunProtonVexa(env, paths, std::move(environment), arguments)
            : RunProton(env, paths, std::move(environment), arguments);
    if (format == ExecutableFormat::Script) {
        // FEX's ELF loader does not parse shebangs. Resolve Linux interpreters
        // explicitly so shell/Python helpers never reach the Android kernel.
        std::ifstream script(paths.executable);
        std::array<char, 258> shebang{};
        script.getline(shebang.data(), shebang.size());
        const auto read = script.gcount();
        const auto length = read > 0 && !script.eof() ? read - 1 : read;
        const std::string line(shebang.data(), static_cast<size_t>(length));
        if (script.fail() || line.size() > 256 || line.find('\0') != std::string::npos)
            return Failure(Code::BadExecutable, "Invalid or overlong shebang");
        const auto start = line.find_first_not_of(" \t", 2);
        if (start == std::string::npos) return Failure(Code::BadExecutable, "Missing shebang interpreter");
        const auto end = line.find_first_of(" \t\r", start);
        auto interpreter = line.substr(start, end - start);
        std::string option;
        if (end != std::string::npos) {
            const auto optionStart = line.find_first_not_of(" \t\r", end);
            if (optionStart != std::string::npos) option = line.substr(optionStart);
        }
        if (!option.empty() && option.back() == '\r') option.pop_back();
        if (interpreter == "/usr/bin/env") {
            if (option.empty() || option.find_first_of(" \t=") != std::string::npos)
                return Failure(Code::BadExecutable, "Unsupported env shebang; use an explicit Linux interpreter");
            auto search = Value(environment, "PATH");
            if (search.empty()) search = "/usr/bin:/bin";
            interpreter.clear();
            size_t offset = 0;
            do {
                const auto next = search.find(':', offset);
                const auto dir = search.substr(offset, next - offset);
                const auto candidate = GuestPath(paths.rootfs, (dir.empty() ? paths.workingDir : dir) + "/" + option);
                if (Vexa::Common::IsExecutable(candidate)) { interpreter = candidate; break; }
                if (next == std::string::npos) break;
                offset = next + 1;
            } while (true);
            option.clear();
        } else interpreter = GuestPath(paths.rootfs, interpreter);
        const auto interpreterType = DetectExecutableFormat(interpreter);
        if (interpreterType != ExecutableFormat::Elf32 && interpreterType != ExecutableFormat::Elf64)
            return Failure(Code::BadExecutable, "Shebang needs an installed x86 Linux ELF interpreter", interpreter);
        arguments.insert(arguments.begin(), paths.executable);
        if (!option.empty()) arguments.insert(arguments.begin(), option);
        paths.executable = interpreter;
    } else if (format != ExecutableFormat::Elf32 && format != ExecutableFormat::Elf64)
        return Failure(Code::BadExecutable, "Unsupported executable format (expected x86 ELF or PE)");
    return StartRuntime(env, paths, environment, arguments);
}
}

// Optional bridge imported by the checked-in FEX LinuxEmulation patch.
extern "C" __attribute__((visibility("default")))
int Vexa_IsPortableExecutable(const char *path) {
    if (!path) return 0;
    const auto format = Vexa::Runtime::DetectExecutableFormat(path);
    return format == ExecutableFormat::Pe32 || format == ExecutableFormat::Pe64;
}
extern "C" __attribute__((visibility("default")))
bool Vexa_IsStandaloneLoader() {
    // A forked guest child owns its whole process even when the worker embeds the
    // runtime: there is no JVM behind it to return to, so its exit must be real.
    return standalone.load() || ::syscall(SYS_getpid) != runtimeProcess;
}
