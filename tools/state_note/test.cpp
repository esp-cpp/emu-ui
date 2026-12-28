// StateNote with the power going at every write, before, after and in the middle
// of it: a state that is not whole must never pass as Good or Unknown.
//
//   g++ -std=gnu++20 -Iinclude -include tools/state_note/power.h src/state_note.cpp tools/state_note/test.cpp
//
// (power.h: the writes of both files go through power_write(), which "cuts" by a
// longjmp; the open files are closed by the next start.)
#include "emu-ui/state_note.hpp"

#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

#undef write
#undef open
static int s_cut, s_how, s_writes;
static jmp_buf s_off;
static std::vector<int> s_open;

int power_open(const char *path, int flags, int mode) {
  const int fd = open(path, flags, mode);
  if (fd >= 0) s_open.push_back(fd);
  return fd;
}
long power_write(int fd, const void *p, size_t n) {
  if (++s_writes == s_cut) {
    if (s_how) (void)!write(fd, p, s_how == 1 ? n : n / 2);
    longjmp(s_off, 1);
  }
  return write(fd, p, n);
}
#define write power_write

using emu_ui::StateNote;
static const std::string kState = "t.sav", kPicture = "t.sav.bin", kPaused = "t.paused";
using Bytes = std::vector<unsigned char>;

static Bytes pattern(size_t n, unsigned seed) {
  Bytes b(n);
  for (auto &c : b) c = (seed = seed * 1103515245 + 12345) >> 16;
  return b;
}
static void put(const std::string &path, const Bytes &b) {
  FILE *f = fopen(path.c_str(), "wb");
  fwrite(b.data(), 1, b.size(), f);
  fclose(f);
}
static Bytes get(const std::string &path) {
  Bytes b;
  if (FILE *f = fopen(path.c_str(), "rb")) {
    for (int c; (c = fgetc(f)) != EOF;) b.push_back(c);
    fclose(f);
  }
  return b;
}
static Bytes picture(int w, int h, unsigned seed) {
  Bytes b = pattern(4 + 2 * w * h, seed);
  b[0] = w >> 8, b[1] = w, b[2] = h >> 8, b[3] = h;
  return b;
}
static const char *name(StateNote::Check c) {
  static const char *const n[] = {"unknown", "good", "unfinished", "changed", "unreadable"};
  return n[static_cast<int>(c)];
}
static int s_wrong;
static void expect(const char *what, StateNote::Check c, StateNote::Check want) {
  if (c != want) printf("WRONG %s: %s, not %s\n", what, name(c), name(want)), s_wrong++;
}
// a core's save: the file in pieces
static bool core_saves(const Bytes &b) {
  const int fd = power_open(kState.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
  for (size_t at = 0; at < b.size(); at += 1000) power_write(fd, &b[at], b.size() - at < 1000 ? b.size() - at : 1000);
  close(fd);
  s_open.clear();
  return true;
}

int main() {
  const Bytes old_state = pattern(5000, 1), new_state = pattern(5000, 2), old_picture = picture(16, 9, 3), paused = picture(20, 10, 4);
  put(kPaused, paused);
  StateNote note(kState, kPicture);
  // what is there before: nothing, a state and its picture from an older firmware, one with a note, one whose picture was cut off
  const char *const befores[] = {"nothing", "no note", "a note", "half a picture"};
  static int before, cut; // (not in registers: longjmp)
  for (before = 0; before < 4; before++) {
    int cuts = 0, whole_refused = 0, half_refused = 0;
    for (int how = 0; how < 3; how++) {
      for (cut = 1;; cut++) {
        s_cut = 0;
        remove(kState.c_str()), remove(kPicture.c_str());
        if (before) {
          put(kState, old_state);
          put(kPicture, old_picture);
          if (before == 2) note.begin(), note.finish(kPaused);
          if (before == 3) put(kPicture, Bytes(old_picture.begin(), old_picture.begin() + 50));
        }
        s_cut = cut, s_how = how, s_writes = 0;
        volatile bool done = false;
        if (!setjmp(s_off)) {
          note.begin();
          core_saves(new_state);
          if (!note.finish(kPaused)) printf("WRONG finish\n"), s_wrong++;
          done = true;
        }
        s_cut = 0;
        for (int fd : s_open) close(fd);
        s_open.clear();
        const auto c = note.check();
        const Bytes now = get(kState);
        const bool whole = now == new_state || (before && now == old_state);
        if (done) { // (no write left to cut)
          expect("a whole save", c, StateNote::Check::Good);
          const Bytes p = get(kPicture);
          if (p.size() != paused.size() + 16 || memcmp(p.data(), paused.data(), paused.size())) printf("WRONG picture\n"), s_wrong++;
          break;
        }
        cuts++;
        const bool passes = c == StateNote::Check::Good || c == StateNote::Check::Unknown;
        // (no state at all: the slot is empty)
        if (!whole && passes && !now.empty()) printf("WRONG %s, write %d (%d): half a state passes as %s\n", befores[before], cut, how, name(c)), s_wrong++;
        if (whole && !passes) whole_refused++;
        if (!whole && !passes) half_refused++;
      }
    }
    printf("%-16s %d cuts: %d half states refused, %d whole ones refused to be safe\n", befores[before], cuts, half_refused, whole_refused);
  }
  // damage, a refused save, a missing picture
  put(kState, new_state), put(kPicture, old_picture);
  expect("an old state", note.check(), StateNote::Check::Unknown);
  note.begin(), note.cancel();
  expect("an old one after a refused save", note.check(), StateNote::Check::Unknown);
  if (const Bytes p = get(kPicture); p.size() < old_picture.size() || memcmp(p.data(), old_picture.data(), old_picture.size())) printf("WRONG picture after a refused save\n"), s_wrong++;
  note.begin(), note.finish(kPaused);
  expect("saved", note.check(), StateNote::Check::Good);
  note.begin(), note.cancel();
  expect("after a refused save", note.check(), StateNote::Check::Good);
  Bytes b = new_state;
  b[4000] ^= 1;
  put(kState, b);
  expect("one bit", note.check(), StateNote::Check::Changed);
  put(kState, Bytes(new_state.begin(), new_state.begin() + 2500));
  expect("half", note.check(), StateNote::Check::Changed);
  put(kState, {});
  expect("empty", note.check(), StateNote::Check::Changed);
  put(kState, new_state);
  expect("put back", note.check(), StateNote::Check::Good);
  put(kPicture, old_picture);
  expect("an older firmware's save", note.check(), StateNote::Check::Unknown);
  remove(kPicture.c_str());
  expect("no picture", note.check(), StateNote::Check::Unknown);
  note.begin(), note.cancel();
  if (FILE *f = fopen(kPicture.c_str(), "rb")) printf("WRONG a picture is left\n"), s_wrong++, fclose(f);
  note.begin(), note.finish("t.none");
  expect("without a paused picture", note.check(), StateNote::Check::Good);
  // the CRC is zlib's: for "123456789" 0xCBF43926
  const char digits[] = "123456789";
  put(kState, Bytes(digits, digits + 9));
  note.begin(), note.finish(kPaused);
  b = get(kPicture);
  const unsigned char *n = &b[paused.size()];
  if (memcmp(n, "EST1\x09\0\0\0\x26\x39\xF4\xCB", 12)) printf("WRONG note\n"), s_wrong++;
  for (const auto &p : {kState, kPicture, kPaused}) remove(p.c_str());
  printf("%s, %d wrong\n", s_wrong ? "FAILED" : "all right", s_wrong);
  return s_wrong != 0;
}
