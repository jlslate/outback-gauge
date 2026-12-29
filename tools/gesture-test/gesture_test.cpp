#include "gesture.h"
#include <cstdio>
#include <vector>
#include <string>

const char *name(TouchEvent e) {
  switch (e) { case TouchEvent::Tap: return "Tap"; case TouchEvent::LongPress: return "LongPress"; case TouchEvent::DoubleTap: return "DoubleTap"; case TouchEvent::Hold: return "Hold"; case TouchEvent::SwipeUp: return "SwipeUp"; case TouchEvent::SwipeDown: return "SwipeDown";
    default: return "None"; }
}
struct Sample { bool report, down; int x, y; };
// Polls every 20 ms; returns all non-None events in order.
std::string run(const std::vector<Sample> &s, int tailPolls = 30) {
  GestureDetector g; std::string out; uint32_t t = 1000;
  auto feed = [&](Sample v) { TouchEvent e = g.step(v.report, v.down, v.x, v.y, t); if (e != TouchEvent::None) out += std::string(out.empty() ? "" : ",") + name(e); t += 20; };
  for (auto v : s) feed(v);
  for (int i = 0; i < tailPolls; i++) feed({false, false, 0, 0});
  return out.empty() ? "None" : out;
}
std::vector<Sample> hold(int n, int x, int y) { return std::vector<Sample>(n, {true, true, x, y}); }
std::vector<Sample> operator+(std::vector<Sample> a, const std::vector<Sample> &b) { a.insert(a.end(), b.begin(), b.end()); return a; }
std::vector<Sample> lift(int x, int y) { return {{true, false, x, y}}; }
std::vector<Sample> drag(int x0, int y0, int x1, int y1, int n) { std::vector<Sample> v; for (int i = 0; i <= n; i++) v.push_back({true, true, x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n}); return v; }
std::vector<Sample> sparse(int n, int x, int y, int every) { std::vector<Sample> v; for (int i = 0; i < n; i++) v.push_back(i % every == 0 ? Sample{true, true, x, y} : Sample{false, false, 0, 0}); return v; }

int main() {
  struct Case { const char *what; std::vector<Sample> s; const char *expect; } cases[] = {
    {"tap with lift report", hold(5, 200, 200) + lift(200, 200), "Tap"},
    {"tap ended by report gap", hold(5, 200, 200), "Tap"},
    {"tap with jitter", drag(200, 200, 212, 190, 5), "Tap"},
    {"long press (nothing is reset on the way)", hold(120, 200, 200) + lift(200, 200), "LongPress"},
    {"long press then gap", hold(120, 200, 200), "LongPress"},
    {"swipe is not a tap", drag(320, 200, 100, 210, 10) + lift(100, 210), "None"},
    {"swipe down", drag(200, 80, 210, 330, 10), "SwipeDown"},
    {"swipe up", drag(200, 330, 190, 80, 10), "SwipeUp"},
    {"short vertical drag is not a swipe", drag(200, 200, 205, 240, 5), "None"},
    {"diagonal drag", drag(100, 100, 300, 250, 10), "None"},
    {"hold 800ms (a hold, not a long press)", hold(40, 200, 200) + lift(200, 200), "Hold"},
    {"hold 1.2 s, no long press", hold(60, 200, 200) + lift(200, 200), "Hold"},
    {"drag then hold still (no hold)", drag(100, 200, 300, 200, 10) + hold(60, 300, 200), "None"},
    {"intermittent reports while held", sparse(6, 200, 200, 3) + lift(200, 200), "Tap"},
    {"two taps far apart", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(40, {false,false,0,0}) + hold(4, 150, 150) + lift(150, 150), "Tap,Tap"},
    {"double tap", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(5, {false,false,0,0}) + hold(4, 150, 150) + lift(150, 150), "Tap,DoubleTap"},
    {"tap then hold is just a tap and a hold", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(5, {false,false,0,0}) + hold(40, 200, 200) + lift(200, 200), "Tap,Hold"},
    {"slow double tap", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(15, {false,false,0,0}) + hold(4, 150, 150) + lift(150, 150), "Tap,DoubleTap"},
    {"deliberate double tap, 450 ms between taps", hold(5, 200, 200) + lift(200, 200) + std::vector<Sample>(22, {false,false,0,0}) + hold(5, 150, 150) + lift(150, 150), "Tap,DoubleTap"},
    {"double tap, no lift reports (ended by report gaps)", hold(4, 200, 200) + std::vector<Sample>(25, {false,false,0,0}) + hold(4, 150, 150), "Tap,DoubleTap"},
    {"two taps just too far apart", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(40, {false,false,0,0}) + hold(4, 200, 200) + lift(200, 200), "Tap,Tap"},
    {"hold ends a press at 700 ms", hold(35, 200, 200) + lift(200, 200), "Hold"},
    // A fingertip rolls while it waits: 2.7 mm of allowance was not enough for a
    // two-second press and the Wi-Fi page often would not open.
    {"long press with the fingertip rolling 55 px", drag(200, 200, 255, 215, 105), "LongPress"},
    {"long press rolling past what a tap may wander", drag(200, 200, 180, 240, 110), "LongPress"},
    {"a hold that rolls 35 px is still a hold", drag(200, 200, 235, 210, 40) + lift(235, 210), "Hold"},
    {"a slow swipe still beats the looser hold", drag(200, 80, 205, 160, 35) + lift(205, 160), "SwipeDown"},
    {"long press survives a 300 ms report gap", hold(50, 200, 200) + std::vector<Sample>(15, {false,false,0,0}) + hold(60, 200, 200), "LongPress"},
    {"a gap mid-press no longer splits it into a hold", hold(40, 200, 200) + std::vector<Sample>(9, {false,false,0,0}) + hold(70, 200, 200), "LongPress"},
    {"triple tap", hold(4, 200, 200) + lift(200, 200) + std::vector<Sample>(5, {false,false,0,0}) + hold(4, 150, 150) + lift(150, 150) + std::vector<Sample>(5, {false,false,0,0}) + hold(4, 150, 150) + lift(150, 150), "Tap,DoubleTap,Tap"},
  };
  int fails = 0;
  for (auto &c : cases) { std::string got = run(c.s); bool ok = got == c.expect; fails += !ok;
    printf("%s  %-52s got %-12s expect %s\n", ok ? "PASS" : "FAIL", c.what, got.c_str(), c.expect); }
  printf("%d failed\n", fails); return fails;
}
