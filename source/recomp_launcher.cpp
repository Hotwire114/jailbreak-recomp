// Achievements reported to RecompLauncher. LGPL-2.1-or-later. Original author code, written from the
// channel's documentation (github.com/elripalda/RecompAchievements, docs/SPEC.md, "The channel").
//
// RecompLauncher starts Jailbreak Recomp with RL_SESSION: \\.\pipe\RecompLauncher-<session> on Windows, a
// socket's path on Linux; our launcher hands it on to the game. Each side writes one JSON object per line.
// The game says hello, then sends achievements by their event names (achievements.h), the ones in the
// list on RecompLauncher (recomp-achievements.json).
//
// A thread of its own does the talking: the game only adds a line to the queue, so a slow or closed
// launcher never holds up a frame. Lines wait, in order, until they are sent; a lost connection is
// looked for again every 2 s.
#include "recomp_launcher.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__ANDROID__)
#include <cerrno>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
namespace {
std::atomic<bool> on;
std::atomic<std::uint32_t> frame;
// Never freed: the thread is still using them when the game ends.
struct Shared {std::string session, version; std::mutex lock; std::condition_variable wake; std::deque<std::string> lines;};
Shared& our = *new Shared;
std::mutex& lock = our.lock;
std::condition_variable& wake = our.wake;
std::deque<std::string>& lines = our.lines;     // under lock
std::string& session = our.session;
std::string& version = our.version;
void put(std::string line) {
    {std::lock_guard<std::mutex> l(lock); if (lines.size() < 256) lines.push_back(std::move(line));}
    wake.notify_one();
}
void nap(int ms) {std::this_thread::sleep_for(std::chrono::milliseconds(ms));}
#ifdef _WIN32
const char kPrefix[] = "\\\\.\\pipe\\RecompLauncher-";
bool ours(const char* s) {return !std::strncmp(s, kPrefix, sizeof kPrefix - 1) && std::strlen(s) < 256;}
HANDLE link = INVALID_HANDLE_VALUE;
bool open_link() {
    // The launcher may identify the game's user, not act as them.
    link = CreateFileA(session.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (link != INVALID_HANDLE_VALUE) return true;
    nap(GetLastError() == ERROR_PIPE_BUSY ? 100 : 2000); return false;
}
void close_link() {CloseHandle(link); link = INVALID_HANDLE_VALUE;}
bool send_text(const std::string& s) {DWORD n = 0; return WriteFile(link, s.data(), (DWORD)s.size(), &n, nullptr) && n == s.size();}
// What the launcher says (its list, "quiet", "peek") needs no answer here; it is read so that its side never fills up.
bool drain() {
    DWORD ready = 0; if (!PeekNamedPipe(link, nullptr, 0, nullptr, &ready, nullptr)) return false;
    char b[4096]; while (ready) {DWORD n = 0; if (!ReadFile(link, b, ready < sizeof b ? ready : (DWORD)sizeof b, &n, nullptr) || !n) return false; ready -= n;}
    return true;
}
#elif !defined(__ANDROID__)
bool ours(const char* s) {return s[0] == '/' && std::strlen(s) < sizeof(sockaddr_un{}.sun_path);}
int link_fd = -1;
bool open_link() {
    link_fd = ::socket(AF_UNIX, SOCK_STREAM, 0); sockaddr_un a{}; a.sun_family = AF_UNIX; std::strncpy(a.sun_path, session.c_str(), sizeof a.sun_path - 1);
    if (link_fd >= 0 && !::connect(link_fd, reinterpret_cast<sockaddr*>(&a), sizeof a)) return true;
    if (link_fd >= 0) ::close(link_fd);
    link_fd = -1; nap(2000); return false;
}
void close_link() {::close(link_fd); link_fd = -1;}
bool send_text(const std::string& s) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    for (std::size_t at = 0; at < s.size();) {const ssize_t n = ::send(link_fd, s.data() + at, s.size() - at, flags); if (n < 0 && errno == EINTR) continue; if (n <= 0) return false; at += (std::size_t)n;}
    return true;
}
bool drain() {
    char b[4096]; for (;;) {const ssize_t n = ::recv(link_fd, b, sizeof b, MSG_DONTWAIT); if (n > 0) continue; return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);}
}
#else
// Android: RecompLauncher hands the session over in the intent, not in the environment (not done).
bool ours(const char*) {return false;}
bool open_link() {nap(2000); return false;}
void close_link() {}
bool send_text(const std::string&) {return false;}
bool drain() {return false;}
#endif
void talk() {
    std::string casual;
    for (;;) {
        if (!open_link()) continue;
        bool ok = send_text("{\"t\":\"hello\",\"sdk\":1,\"console\":\"psx\",\"memory\":false,\"game\":\"jailbreak-recomp\"" + (version.empty() ? "" : ",\"version\":\"" + version + "\"") + "}\n");
        if (ok) {std::printf("rr: connected to RecompLauncher\n"); std::fflush(stdout);}
        if (ok && !casual.empty()) ok = send_text(casual);   // said before, on a connection that is gone
        while (ok && (ok = drain())) {
            std::string line;
            {std::unique_lock<std::mutex> l(lock); if (lines.empty()) wake.wait_for(l, std::chrono::milliseconds(250)); if (lines.empty()) continue; line = lines.front();}
            // A line that did not get through goes again, whole, on the next connection.
            if ((ok = send_text(line))) {if (line.rfind("{\"t\":\"casual\"", 0) == 0) casual = line; std::lock_guard<std::mutex> l(lock); lines.pop_front();}
        }
        close_link(); std::printf("rr: RecompLauncher closed the connection\n"); std::fflush(stdout); nap(2000);
    }
}
}
namespace rrpc {
void rl_start() {
    static bool done; if (done) return; done = true;
    const char* s = std::getenv("RL_SESSION"), *v = std::getenv("RR_GAME_VERSION");   // the second: launcher.c game_environment
    if (!s || !ours(s)) return;
    session = s; if (v && std::strlen(v) < 32 && std::strspn(v, "0123456789.") == std::strlen(v)) version = v;
    std::thread(talk).detach(); on = true;
}
void rl_stop() {   // the last lines, for up to 0.3 s
    if (!on) return;
    for (int i = 0; i < 30; i++) {{std::lock_guard<std::mutex> l(lock); if (lines.empty()) break;} nap(10);}
}
bool rl_on() {return on;}
void rl_frame() {frame++;}
void rl_event(const char* name, bool earlier) {
    if (!on || !name) return;
    char l[160]; std::snprintf(l, sizeof l, "{\"t\":\"event\",\"name\":\"%s\",\"frame\":%u%s}\n", name, (unsigned)frame.load(), earlier ? ",\"earlier\":true" : ""); put(l);
}
void rl_save_loaded() {if (!on) return; char l[96]; std::snprintf(l, sizeof l, "{\"t\":\"save_loaded\",\"frame\":%u}\n", (unsigned)frame.load()); put(l);}
void rl_casual(const char* reason) {if (!on) return; char l[160]; std::snprintf(l, sizeof l, "{\"t\":\"casual\",\"reason\":\"%s\"}\n", reason); put(l);}
}
