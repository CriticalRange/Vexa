#pragma once
// Just enough of the socket calls for logic_test.cpp to run wire_io.h and pixel_stream.h on Windows. Every
// fake descriptor is a pipe to the test: what the code sends piles up in `sent`, `incoming` is what it reads.
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/types.h>

struct FakeSocket {
    std::string sent, incoming;
    bool open = true;
    size_t chunk = ~size_t(0); // at most this much moves in one call
};
inline FakeSocket fakeSocket;
enum { AF_UNIX = 1, SOCK_STREAM = 1, SOCK_CLOEXEC = 0, SOL_SOCKET = 1, SO_SNDTIMEO = 1, SO_RCVTIMEO = 2, MSG_NOSIGNAL = 0, POLLIN = 1 };
struct sockaddr {};
struct sockaddr_un { int sun_family; char sun_path[108]; };
struct pollfd { int fd; short events, revents; };
inline int socket(int, int, int) { return 1000; }
inline int connect(int, const sockaddr *, size_t) { return fakeSocket.open ? 0 : -1; }
inline int setsockopt(int, int, int, const void *, size_t) { return 0; }
inline ssize_t send(int, const void *data, size_t size, int) {
    if (!fakeSocket.open) return -1;
    size = size < fakeSocket.chunk ? size : fakeSocket.chunk;
    fakeSocket.sent.append(static_cast<const char *>(data), size);
    return ssize_t(size);
}
inline ssize_t recv(int, void *data, size_t size, int) {
    size = size < fakeSocket.chunk ? size : fakeSocket.chunk;
    size = fakeSocket.incoming.copy(static_cast<char *>(data), size);
    fakeSocket.incoming.erase(0, size);
    return ssize_t(size); // 0: the other side is gone
}
inline int poll(pollfd *fds, int, int) { return fds->revents = !fakeSocket.incoming.empty() || !fakeSocket.open; }
inline int fakeClose(int) { return 0; }
#include <unistd.h>
#define close fakeClose
