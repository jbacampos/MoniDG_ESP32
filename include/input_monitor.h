#pragma once

#include "input_group.h"
#include "types.h"

// ESP32 GPIO acquisition adapter. InputGroup remains the pure, host-testable
// policy that gates publication until all four inputs have settled.
class InputMonitor {
public:
   void begin();
   void update(uint32_t now);

   bool changed() const { return changed_; }
   void clearChanged() { changed_ = false; }
   const PowerState &state() const { return state_; }
   bool settled() const { return group_.settled(); }

private:
   struct Pin {
      uint8_t gpio = 0;
      bool inverted = false;
   };

   Pin pins_[InputGroup::COUNT]{};
   InputGroup group_{};
   PowerState state_{};
   bool changed_ = false;
   bool initialStatePending_ = false;

   void readLevels(bool levels[InputGroup::COUNT]) const;
   void rebuild();
};