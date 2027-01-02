// The parts of the Wine display driver that need neither Wine nor Android. On the PC:
//   python guest-tests/winedrv/run.py
#include "desktop_logic.h"
#include "keys.h"
#include "modes.h"
#include "pixel_stream.h"
#include "pixels.h"

#include <cstdio>
#include <cstdlib>

using namespace Vexa::WineDrv;

#define CHECK(condition) do { if (!(condition)) { std::printf("line %d: %s\n", __LINE__, #condition); std::exit(1); } } while (0)

static std::string Bytes(const vexa_wire &m) { return {reinterpret_cast<const char *>(&m), sizeof m}; }
static vexa_wire Reply(uint32_t type, uint32_t index, uint32_t serial = 0) {
    vexa_wire m = vexa_wire_make(type, 0);
    m.buffer.index = index;
    m.serial = serial;
    return m;
}

static void Protocol() {
    // The layout is what the other side reads; a change needs a new magic.
    vexa_wire m = vexa_wire_make(VEXA_SURFACE, 0x1122334455667788);
    m.surface = {1, 2, 3, 4, VEXA_VISIBLE, 0xabcd};
    m.serial = 7;
    const std::string bytes = Bytes(m);
    CHECK(bytes.size() == 64 && bytes.substr(0, 4) == "VWD1" && bytes[4] == 19 && uint8_t(bytes[8]) == 0x88 && bytes[16] == 1 && bytes[28] == 4);
    CHECK(uint8_t(bytes[36]) == 0xcd && bytes[56] == 7 && bytes[60] == 0);

    CHECK(vexa_wire_valid(&m));
    m.magic++;
    CHECK(!vexa_wire_valid(&m));
    m = vexa_wire_make(VEXA_WINDOW, 1);
    m.payload = 4; // a type without one
    CHECK(!vexa_wire_valid(&m));
    m = vexa_wire_make(VEXA_CLIPBOARD, 0);
    m.payload = VEXA_WIRE_MAX_PAYLOAD;
    CHECK(vexa_wire_valid(&m));
    m.payload++;
    CHECK(!vexa_wire_valid(&m));
    m = vexa_wire_make(VEXA_CURSOR_IMAGE, 1);
    m.image = {32, 32, 0, 0};
    m.payload = 32 * 32 * 4;
    CHECK(vexa_wire_valid(&m));
    m.image.width = 33;
    CHECK(!vexa_wire_valid(&m));
    m.image = {1 << 20, 1 << 12, 0, 0}; // the product overflows
    m.payload = 0;
    CHECK(!vexa_wire_valid(&m));
    m = Reply(VEXA_PRESENT, VEXA_WIRE_MAX_BUFFERS - 1);
    CHECK(!vexa_wire_valid(&m)); // no size
    m.buffer.width = m.buffer.height = VEXA_WIRE_MAX_SIZE;
    CHECK(vexa_wire_valid(&m));
    m.buffer.index++;
    CHECK(!vexa_wire_valid(&m));
    m = vexa_wire_make(VEXA_MODE, 0);
    CHECK(!vexa_wire_valid(&m));
}

static void Stream() {
    vexa_stream s;
    fakeSocket = {};
    fakeSocket.chunk = 5; // records arrive in pieces
    CHECK(vexa_stream_open(&s, "/tmp/x", VEXA_ROLE_SURFACE, 42));
    vexa_wire m;
    std::memcpy(&m, fakeSocket.sent.data(), sizeof m);
    CHECK(fakeSocket.sent.size() == 64 && m.type == VEXA_HELLO && m.id == 42 && m.hello.role == VEXA_ROLE_SURFACE);

    auto *buffer = reinterpret_cast<AHardwareBuffer *>(1);
    fakeSocket.incoming = Bytes(Reply(VEXA_READY, 0));
    CHECK(vexa_stream_add(&s, 0, buffer, 10, 20, 0));
    CHECK(vexa_stream_present(&s, 0, 10, 20, 0) && s.buffers[0].shown && s.serial == 1);
    // A release may arrive while the next buffer is handed over.
    fakeSocket.incoming = Bytes(Reply(VEXA_RELEASE, 0, 1)) + Bytes(Reply(VEXA_READY, 1));
    CHECK(vexa_stream_add(&s, 1, buffer, 10, 20, 0) && !s.buffers[0].shown);

    CHECK(vexa_stream_present(&s, 0, 10, 20, 0) && vexa_stream_present(&s, 0, 10, 20, 0) && s.serial == 3);
    fakeSocket.incoming = Bytes(Reply(VEXA_RELEASE, 0, 2));
    CHECK(vexa_stream_poll(&s, 0) && s.buffers[0].shown); // presented again since
    fakeSocket.incoming = Bytes(Reply(VEXA_RELEASE, 0, 3));
    CHECK(vexa_stream_poll(&s, 0) && !s.buffers[0].shown);

    fakeSocket.incoming = Bytes(Reply(VEXA_RELEASE, 200, 3));
    CHECK(!vexa_stream_poll(&s, 0) && s.fd == -1); // never an index beyond the array
    CHECK(!vexa_stream_present(&s, 0, 10, 20, 0) && !vexa_stream_add(&s, 2, buffer, 10, 20, 0) && !vexa_stream_poll(&s, 0));

    fakeSocket = {};
    CHECK(vexa_stream_open(&s, "/tmp/x", VEXA_ROLE_WINDOW, 1));
    fakeSocket.open = false; // the app died
    CHECK(!vexa_stream_poll(&s, 1000) && s.fd == -1);
    CHECK(!vexa_stream_open(&s, "/tmp/x", VEXA_ROLE_WINDOW, 1) && !vexa_stream_open(&s, nullptr, 1, 1));
    CHECK(!vexa_stream_open(&s, std::string(200, 'x').c_str(), 1, 1));
}

static void Places() {
    const Placement wide = Placement::Fit(1280, 720, 2400, 1080, false); // bars left and right
    CHECK(wide.scaleX == 1.5 && wide.scaleY == 1.5 && wide.left == 240 && wide.top == 0);
    CHECK(wide.X(240) == 0 && wide.X(2160) == 1280 && wide.Y(1080) == 720 && wide.X(0) == -160);
    const Placement tall = Placement::Fit(2560, 1080, 1280, 720, false);
    CHECK(tall.scaleX == 0.5 && tall.left == 0 && tall.top == 90);
    const Placement full = Placement::Fit(1280, 720, 2400, 1080, true);
    CHECK(full.scaleX == 1.875 && full.scaleY == 1.5 && !full.left && !full.top);
    CHECK(Placement::Fit(0, 0, 2400, 1080, false) == Placement{});
}

static void Order() {
    Stack s;
    s.Set({30, 20, 10}, 100);
    CHECK(s.Level(10) == 1 && s.Level(20) == 2 && s.Level(30) == 3);
    CHECK(s.Level(99) == 4); // just created
    s.Set({10, 20, 30}, 99); // another process, who looked earlier
    CHECK(s.Level(30) == 3);
    s.Set({10, 30, 20}, 101);
    CHECK(s.Level(10) == 3 && s.Level(20) == 1);
}

static void Mouse() {
    Pointer p;
    p.Screen(1280, 720);
    Motion m = p.Place(100, 200, true);
    CHECK(m.x == 100 && m.y == 200 && !m.relative);
    m = p.Move(-500, 5);
    CHECK(m.x == 0 && m.y == 205 && m.dx == -500 && m.dy == 5);
    m = p.Place(5000, 5000, true);
    CHECK(m.x == 1279 && m.y == 719 && m.dx == 0);
    m = p.Place(5010, 5000, false);
    CHECK(m.x == 1279 && m.dx == 10 && !m.relative); // a camera may still turn at the edge

    p.Clip(Box{100, 100, 200, 200});
    CHECK(p.X() == 199 && p.Y() == 199);
    p.Clip(Box{5000, 0, 6000, 10}); // not on this screen
    CHECK(p.X() == 199);
    p.Clip({});

    // Shown: the game moves it, and that is where it goes on.
    p.Warp(640, 360);
    CHECK(!p.Relative() && p.X() == 640 && p.Move(1, 0).x == 641);
    // Hidden is not yet relative: many games draw a cursor of their own.
    p.Show(false, 641, 360);
    CHECK(!p.Relative() && !p.Move(3, 0).relative);
    p.Warp(640, 360);
    CHECK(p.Relative());
    m = p.Move(0.5, -0.5);
    CHECK(m.relative && m.dx == 0 && m.dy == 0);
    m = p.Move(0.5, -0.75);
    CHECK(m.dx == 1 && m.dy == -1 && m.x == 640);
    // A finger turns the camera by how far it moves, not by where it comes down.
    m = p.Place(10, 10, true);
    CHECK(m.relative && m.dx == 0 && m.dy == 0);
    m = p.Place(30, 5, false);
    CHECK(m.dx == 20 && m.dy == -5);
    p.Show(false, 0, 0); // said again
    CHECK(p.Relative());
    p.Show(true, 300, 310);
    CHECK(!p.Relative() && p.X() == 300 && p.Y() == 310);
    p.Show(true, 5, 5); // late news do not pull the cursor back
    CHECK(p.X() == 300);
    p.Screen(200, 200);
    CHECK(p.X() == 199 && p.Y() == 199);
}

static void Modes() {
    vexa_mode modes[VEXA_MAX_MODES];
    const auto has = [&](int count, int w, int h, int rate) {
        int found = 0;
        for (int i = 0; i < count; ++i) found += modes[i].width == w && modes[i].height == h && modes[i].rate == rate;
        return found == 1;
    };
    int count = vexa_mode_list({1280, 720, 144}, 144, modes);
    CHECK(count <= VEXA_MAX_MODES && has(count, 1280, 720, 60) && has(count, 1280, 720, 144) && has(count, 1920, 1080, 144) && has(count, 640, 480, 60));
    const int usual = count;
    count = vexa_mode_list({1234, 567, 90}, 144, modes);
    CHECK(count == usual + 1 && count <= VEXA_MAX_MODES && has(count, 1234, 567, 90));
    count = vexa_mode_list({800, 600, 60}, 60, modes);
    CHECK(count == usual / 2);
}

static void Keys() {
    CHECK(ScanCode(29) == 0x1e && ScanCode(54) == 0x2c && ScanCode(7) == 0x0b && ScanCode(16) == 0x0a); // A Z 0 9
    CHECK(ScanCode(19) == 0x148 && ScanCode(111) == 1 && ScanCode(4) == 1 && ScanCode(66) == 0x1c && ScanCode(62) == 0x39);
    CHECK(ScanCode(131) == 0x3b && ScanCode(140) == 0x44 && ScanCode(141) == 0x57 && ScanCode(142) == 0x58 && ScanCode(160) == 0x11c);
    CHECK(ScanCode(59) == 0x2a && ScanCode(114) == 0x11d && ScanCode(121) == 0x21d && ScanCode(144) == 0x52 && ScanCode(153) == 0x49);
    CHECK(!ScanCode(96) && !ScanCode(24) && !ScanCode(-1) && !ScanCode(161) && !ScanCode(100000)); // gamepad, volume, nothing
    // No two keys share a scan code, except Back and Escape, and the middle of the d-pad and Enter.
    for (int a = 0; a <= 160; ++a) for (int b = a + 1; b <= 160; ++b)
        if (ScanCode(a) && ScanCode(a) == ScanCode(b)) CHECK((a == 4 && b == 111) || (a == 23 && b == 66));
}

static void Pixels() {
    const vexa_blend opaque{0, 255, VEXA_NO_KEY}, half{0, 128, VEXA_NO_KEY}, premultiplied{0xff000000, 255, VEXA_NO_KEY}, keyed{0, 255, 0x102030};
    CHECK(vexa_blend_opaque(&opaque) && !vexa_blend_opaque(&half) && !vexa_blend_opaque(&keyed) && !vexa_blend_opaque(&premultiplied));
    CHECK(vexa_blend_pixel(0x00112233, &opaque) == 0xff332211);
    CHECK(vexa_blend_pixel(0x80402010, &premultiplied) == 0x80102040);
    CHECK(vexa_blend_pixel(0x00ffffff, &half) == 0x80808080 && vexa_blend_pixel(0x00ff0000, &half) == 0x80000080);
    CHECK(vexa_blend_pixel(0x77102030, &keyed) == 0 && vexa_blend_pixel(0x00102031, &keyed) == 0xff312010);
    for (uint32_t a = 0; a < 256; ++a) for (uint32_t v = 0; v < 256; ++v) { // rounds to the nearest
        const uint32_t want = (v * a * 2 + 255) / 510;
        CHECK(vexa_scale_pixel(v * 0x01010101u, a) == want * 0x01010101u);
    }
    uint32_t from[4 * 3], to[5 * 3];
    for (int i = 0; i < 12; ++i) from[i] = uint32_t(i);
    std::fill(std::begin(to), std::end(to), 0xdeadbeef);
    const uint8_t shape[] = {0xff, 0, 0xbf, 0, 0xff, 0}; // (1, 1) is cut out
    vexa_convert(to, 5, from, 4, 1, 1, 4, 3, &opaque, shape, 2);
    CHECK(to[0] == 0xdeadbeef && to[5] == 0xdeadbeef && to[6] == 0 && to[7] == 0xff060000 && to[13] == 0xff0b0000 && to[9] == 0xdeadbeef && to[14] == 0xdeadbeef);

    // A picture of 3 x 2 turned into 2 x 3; the phone turns it back by 270 degrees.
    const uint32_t picture[] = {1, 2, 3, 4, 5, 6};
    uint32_t turned[2 * 3];
    TurnPixels(turned, 2, picture, 3, 2);
    const uint32_t expected[] = {4, 1, 5, 2, 6, 3};
    CHECK(std::equal(std::begin(turned), std::end(turned), expected));
}

int main() {
    Protocol();
    Stream();
    Places();
    Order();
    Mouse();
    Modes();
    Keys();
    Pixels();
    std::puts("winedrv logic: ok");
}
