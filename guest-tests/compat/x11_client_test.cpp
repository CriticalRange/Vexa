// The production X client against a small X server of its own: split packets, windows over and
// around the game's, and windows that go away meanwhile. Runs on Android or Linux.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#define private public
#include "../../app/src/main/cpp/x11/x11_client.h"
#undef private
#include "../../app/src/main/cpp/x11/x11_client.cpp"
#include <cassert>

using namespace Vexa::X11;
struct Fake {
  uint32_t parent;
  int x, y, width, height;
  bool mapped = true;
  std::vector<uint32_t> children{}; // bottom first
};
static std::map<uint32_t, Fake> windows;

static void Serve(int fd) {
  uint16_t sequence = 0;
  uint8_t request[8];
  while (recv(fd, request, sizeof request, MSG_WAITALL) == sizeof request) {
    ++sequence;
    Bytes reply(32);
    reply[0] = 1;
    const auto found = windows.find(Get32(request + 4));
    if (found == windows.end()) {
      reply[0] = 0; reply[1] = 3; // BadWindow
    } else if (request[0] == 14) {
      reply[1] = 24;
      Put16(reply, 12, uint16_t(found->second.x)); Put16(reply, 14, uint16_t(found->second.y));
      Put16(reply, 16, uint16_t(found->second.width)); Put16(reply, 18, uint16_t(found->second.height));
    } else if (request[0] == 3) {
      reply.resize(44); Put32(reply, 4, 3);
      Put16(reply, 12, 1);
      bool viewable = true;
      for (uint32_t id = found->first; id; id = windows[id].parent) viewable &= windows[id].mapped;
      reply[26] = viewable ? 2 : found->second.mapped ? 1 : 0;
    } else {
      assert(request[0] == 15);
      const auto &children = found->second.children;
      reply.resize(32 + children.size() * 4); Put32(reply, 4, uint32_t(children.size()));
      Put32(reply, 8, 1); Put32(reply, 12, found->second.parent); Put16(reply, 16, uint16_t(children.size()));
      for (size_t n = 0; n < children.size(); ++n) Put32(reply, 32 + n * 4, children[n]);
    }
    Put16(reply, 2, sequence);
    assert(write(fd, reply.data(), 13) == 13);
    assert(write(fd, reply.data() + 13, reply.size() - 13) == ssize_t(reply.size() - 13));
  }
}

int main() {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  // 1: the screen. 10: the game's top-level window, 11 in it: what it draws into. 20: another window.
  windows[1] = {0, 0, 0, 1280, 720, true, {10}};
  windows[10] = {1, 0, 0, 1280, 720, true, {11}};
  windows[11] = {10, 0, 0, 1280, 720};
  std::thread server(Serve, sockets[1]);
  Client client;
  client.impl_->fd = sockets[0]; client.impl_->root = 1; client.impl_->maxRequest = 65535;
  std::string error;
  Place place;
  const auto find = [&] { assert(client.Find(11, place, error)); };
  find();
  assert(place.screenWidth == 1280 && place.screenHeight == 720);
  assert((place.window == Area{0, 0, 1280, 720}) && place.seen == std::vector{place.window});
  puts("PASS a full-screen game is one part");
  windows[10] = {1, 4, 23, 1280, 705, true, {11}}; // as Dead Cells starts
  find();
  assert((place.window == Area{4, 23, 1284, 743}) && (place.seen == std::vector{Area{4, 23, 1280, 720}}));
  puts("PASS a window partly off the screen is cut by the screen and the window around it");
  windows[20] = {1, 100, 100, 200, 50};
  windows[1].children = {20, 10};
  find();
  assert(place.seen.size() == 1);
  windows[1].children = {10, 20};
  find();
  assert(place.seen == Uncovered({4, 23, 1280, 720}, {{100, 100, 300, 150}}) && place.seen.size() == 4);
  windows[20].mapped = false;
  find();
  assert(place.seen.size() == 1);
  puts("PASS only visible windows in front cover the game");
  windows[10].mapped = false;
  find();
  assert(place.seen.empty());
  windows.erase(11);
  find();
  assert(place.seen.empty() && client.impl_->fd >= 0);
  puts("PASS a hidden window and one that is gone are not shown, and the connection lives on");
  shutdown(sockets[1], SHUT_RDWR);
  server.join();
  assert(!client.Find(11, place, error) && client.impl_->fd == -1);
  close(sockets[1]);
  puts("PASS a server that is gone is reported");
}
