#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace emu_ui {

/// A note beside a save state, by which a state that was cut off while it was
/// saved (the power went), or whose file is damaged, is noticed before a core
/// gets it: most of them take what they are given, and some crash on it.
///
/// It is at the end of the slot's picture (<state>.bin: [w:u16be][h:u16be]
/// [RGB565 pixels]), after the pixels, where load_screenshot() does not look:
///
///     "EST" and '0' (being saved), '1' (complete) or '-' (nothing is known)
///     u32le the state's size, u32le its CRC-32, u32le the CRC-32 of these 12 bytes
///
/// A state without one (from before, or from a firmware that has none: it
/// writes the picture anew, without it) is loaded as ever.
class StateNote {
public:
  enum class Check {
    Unknown,    ///< no note: nothing to compare with
    Good,       ///< the file is what was saved
    Unfinished, ///< the save did not come to its end
    Changed,    ///< not the file that was saved
    Unreadable, ///< the card does not give it
  };

  StateNote(std::string state_path, std::string picture_path)
      : state_(std::move(state_path)), picture_(std::move(picture_path)) {}

  /// Before the state is loaded (it is read once for that)
  Check check() const;

  /// Before the state is written: marked as not finished, on the card
  void begin();
  /// It was written: its picture (that of `from`, a file of the same kind; none
  /// if there is none) and the note. False: the state cannot be read back.
  bool finish(const std::string &from);
  /// Nothing was written: the note there was
  void cancel();

private:
  struct Note {
    char tag[4];
    uint32_t size, crc, own;
  };
  static_assert(sizeof(Note) == 16);

  /// Where the note is in the picture's file (behind the pixels; 0: no picture)
  static long note_at(int fd);
  static Note make(char kind, uint32_t size, uint32_t crc);
  static bool valid(const Note &n);
  bool write_note(const Note &n) const;
  bool sum(uint32_t &size, uint32_t &crc) const;

  std::string state_, picture_;
  Note before_{};
  bool had_picture_{false};
};

} // namespace emu_ui
