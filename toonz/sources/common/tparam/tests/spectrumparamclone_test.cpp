// SPDX-License-Identifier: BSD-3-Clause

// The copy constructor of a spectrum parameter's implementation copied the keys
// and left its three flags (dragging, notification, matte) uninitialized, so
// every clone made for an undo backup or by clone() held arbitrary flags and
// addKey on a clone gave the new stop an arbitrary matte state. A clone now
// holds the source's flags. The flags of the source are the opposite of the
// constructor's defaults, so a clone that took the defaults or left garbage
// shows; it is cloned many times, as a freed block of the same size is likely
// to be reused and to carry the garbage that was in it.

#include "tspectrumparam.h"
#include "tparamset.h"
#include "tpixel.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

TSpectrumParamP makeSource(bool matte) {
  std::vector<TSpectrum::ColorKey> keys = {
      TSpectrum::ColorKey(0, TPixel32::Red),
      TSpectrum::ColorKey(1, TPixel32::Blue)};
  TSpectrumParamP source(keys);
  source->enableMatte(matte);
  source->enableNotification(!matte);
  return source;
}

void checkClone(bool matte) {
  const std::string label = matte ? "matte on" : "matte off";
  for (int i = 0; i < 200; ++i) {
    TSpectrumParamP source = makeSource(matte);
    TSpectrumParamP clone  = TSpectrumParamP(source->clone());
    require(clone->getKeyCount() == 2, label + ": the clone keeps the keys");
    require(clone->isMatteEnabled() == matte,
            label + ": the clone holds the source's matte flag");
    require(clone->isNotificationEnabled() == !matte,
            label + ": the clone holds the source's notification flag");

    clone->addKey(0.5, TPixel32(10, 20, 30, 100));
    require(clone->getKeyCount() == 3, label + ": addKey adds a stop");
    require(clone->getColor(2)->isMatteEnabled() == matte,
            label + ": the stop added to the clone follows the matte flag");
    require(source->getKeyCount() == 2,
            label + ": the source is not changed by its clone");
  }
}

// copy(src) copies the values only, as the other parameters do: the flags of
// the target stay
void checkCopyKeepsTargetFlags() {
  TSpectrumParamP source = makeSource(true);
  TSpectrumParamP target = makeSource(false);
  target->copy(source.getPointer());
  require(!target->isMatteEnabled() && target->isNotificationEnabled(),
          "copy leaves the target's flags");
}

}  // namespace

int main() {
  try {
    checkClone(false);
    std::cout << "  clone with the flags off: holds the source's flags"
              << std::endl;
    checkClone(true);
    std::cout << "  clone with the flags on: holds the source's flags"
              << std::endl;
    checkCopyKeepsTargetFlags();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "spectrumparamclone: PASS" << std::endl;
  return 0;
}
