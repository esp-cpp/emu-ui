#include "emu-ui/state_note.hpp"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

#if __has_include(<esp_rom_crc.h>)
#include <esp_rom_crc.h>
#endif

namespace emu_ui {
namespace {

// zlib's CRC-32, going on from `crc` (0 at first)
uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n) {
#if __has_include(<esp_rom_crc.h>)
  return esp_rom_crc32_le(crc, p, n);
#else
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    for (int i = 0; i < 8; i++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
  }
  return ~crc;
#endif
}

// what the files are read by: from the heap, or a little of the stack
struct Buffer {
  uint8_t small[512];
  uint8_t *big = static_cast<uint8_t *>(malloc(kBig));
  uint8_t *data() { return big ? big : small; }
  size_t size() const { return big ? kBig : sizeof small; }
  Buffer() = default;
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  ~Buffer() { free(big); }
  static constexpr size_t kBig = 16 * 1024;
};

bool write_all(int fd, const void *p, size_t n) { return write(fd, p, n) == static_cast<ssize_t>(n); }

} // namespace

long StateNote::note_at(int fd) {
  uint8_t h[4];
  if (lseek(fd, 0, SEEK_SET) != 0 || read(fd, h, sizeof h) != static_cast<ssize_t>(sizeof h)) return 0;
  return 4 + 2L * (h[0] << 8 | h[1]) * (h[2] << 8 | h[3]);
}

StateNote::Note StateNote::make(char kind, uint32_t size, uint32_t crc) {
  Note n{{'E', 'S', 'T', kind}, size, crc, 0};
  n.own = crc32(0, reinterpret_cast<const uint8_t *>(&n), offsetof(Note, own));
  return n;
}

bool StateNote::valid(const Note &n) {
  return !memcmp(n.tag, "EST", 3) && n.own == crc32(0, reinterpret_cast<const uint8_t *>(&n), offsetof(Note, own));
}

bool StateNote::sum(uint32_t &size, uint32_t &crc) const {
  size = crc = 0;
  const int fd = open(state_.c_str(), O_RDONLY);
  if (fd < 0) return false;
  Buffer b;
  ssize_t n;
  while ((n = read(fd, b.data(), b.size())) > 0) {
    crc = crc32(crc, b.data(), n);
    size += n;
  }
  close(fd);
  return n == 0 && size > 0;
}

StateNote::Check StateNote::check() const {
  Note n{};
  const int fd = open(picture_.c_str(), O_RDONLY);
  if (fd >= 0) {
    const long at = note_at(fd);
    if (!at || lseek(fd, at, SEEK_SET) != at || read(fd, &n, sizeof n) != static_cast<ssize_t>(sizeof n)) n = {};
    close(fd);
  }
  if (!valid(n) || n.tag[3] == '-') return Check::Unknown;
  if (n.tag[3] == '0') return Check::Unfinished;
  uint32_t size, crc;
  if (!sum(size, crc)) return size || access(state_.c_str(), F_OK) ? Check::Unreadable : Check::Changed;
  return size == n.size && crc == n.crc ? Check::Good : Check::Changed;
}

bool StateNote::write_note(const Note &n) const {
  const int fd = open(picture_.c_str(), O_RDWR);
  if (fd < 0) return false;
  const long at = note_at(fd);
  const bool ok = at && lseek(fd, at, SEEK_SET) == at && write_all(fd, &n, sizeof n) && fsync(fd) == 0;
  return close(fd) == 0 && ok;
}

void StateNote::begin() {
  before_ = make('-', 0, 0);
  int fd = open(picture_.c_str(), O_RDONLY);
  had_picture_ = fd >= 0;
  if (had_picture_) {
    const long at = note_at(fd);
    const bool whole = at && lseek(fd, 0, SEEK_END) >= at; // (else: cut off itself)
    Note n{};
    if (whole && lseek(fd, at, SEEK_SET) == at && read(fd, &n, sizeof n) == static_cast<ssize_t>(sizeof n) && valid(n)) {
      before_ = n;
    }
    close(fd);
    if (whole) {
      write_note(make('0', 0, 0));
      return;
    }
  }
  // no picture yet: one of no size, for the note
  fd = open(picture_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return;
  const uint8_t none[4] = {};
  const Note n = make('0', 0, 0);
  if (write_all(fd, none, sizeof none) && write_all(fd, &n, sizeof n)) fsync(fd);
  close(fd);
}

void StateNote::cancel() {
  if (had_picture_) {
    write_note(before_);
  } else {
    remove(picture_.c_str());
  }
}

bool StateNote::finish(const std::string &from) {
  uint32_t size, crc;
  if (!sum(size, crc)) return false;
  // The picture, and the note after it. (Cut off here, there is no note: the
  // state itself is whole.)
  const int out = open(picture_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (out < 0) return true;
  Buffer b;
  bool ok = false;
  if (const int in = open(from.c_str(), O_RDONLY); in >= 0) {
    long left = note_at(in);
    ok = left > 4 && lseek(in, 0, SEEK_END) >= left && lseek(in, 0, SEEK_SET) == 0;
    while (ok && left > 0) {
      const size_t n = left < static_cast<long>(b.size()) ? left : b.size();
      ok = read(in, b.data(), n) == static_cast<ssize_t>(n) && write_all(out, b.data(), n);
      left -= n;
    }
    close(in);
  }
  if (!ok) {
    const uint8_t none[4] = {};
    if (lseek(out, 0, SEEK_SET) == 0) write_all(out, none, sizeof none);
  }
  const long at = ok ? lseek(out, 0, SEEK_CUR) : 4;
  const Note n = make('1', size, crc);
  if (lseek(out, at, SEEK_SET) == at && write_all(out, &n, sizeof n)) fsync(out);
  close(out);
  return true;
}

} // namespace emu_ui
