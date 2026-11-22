// SPDX-License-Identifier: BSD-3-Clause

// TXsheet::SoundProperties::m_frameRate is the rate TXsheet::makeSound mixes
// the sound columns at. It used to be an int, so 23.976, 29.97 and 12.5 fps
// were mixed at 23, 29 and 12 and every clip after the first frame sounded
// late. The rate is a double now. This test checks the type and that a
// fractional rate is kept whole, then (where the mix can be built) that a
// mix of 24 frames has the length of 24 frames at that rate.
//
// makeSound adapts the mix to the default audio output device, so the second
// part ends with a note and no failure when the machine has no device.

#include "tsound.h"
#include "texception.h"
#include "tconvert.h"
#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/txshsoundlevel.h"
#include "toonz/txsheet.h"
#include "toutputproperties.h"

#include <QCoreApplication>

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

static_assert(std::is_same<decltype(TXsheet::SoundProperties::m_frameRate),
                           double>::value,
              "SoundProperties::m_frameRate must keep a fractional rate");

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

const double Rates[] = {24000.0 / 1001, 30000.0 / 1001, 12.5, 24.0};
const int MixedFrames = 24;
const int ClipRate    = 44100;

void checkPropertiesKeepTheRate() {
  TXsheet::SoundProperties properties;
  require(properties.m_frameRate == -1,
          "the default rate is -1, which means the sound level's own rate");
  for (double rate : Rates) {
    properties.m_frameRate = rate;
    require(properties.m_frameRate == rate,
            "a stored rate of " + std::to_string(rate) + " reads back as " +
                std::to_string(properties.m_frameRate));
  }
}

// Four seconds of a constant signal: only the length of the mix is checked.
TSoundTrackP makeClip() {
  const int count = ClipRate * 4;
  TSoundTrackP track = TSoundTrack::create(
      TSoundTrackFormat(ClipRate, 16, 1, TSound::INT), count);
  auto* samples =
      reinterpret_cast<int16_t*>(const_cast<UCHAR*>(track->getRawData()));
  for (int i = 0; i < count; ++i) samples[i] = 1000;
  return track;
}

// The sample count the native mix gives a range of whole frames: the range in
// seconds times the rate, rounded up unless it is within the native epsilon of
// the value below.
int expectedSamples(int frames, double fps, double sampleRate) {
  const double exact = double(frames) / fps * sampleRate;
  int count          = int(exact);
  if (double(count) < exact - 1e-8) ++count;
  return count;
}

// Returns false when the machine has no audio output device
bool checkMixLength(double fps) {
  ToonzScene scene;
  scene.getProperties()->getOutputProperties()->setFrameRate(fps);

  TXshSoundLevel* level = new TXshSoundLevel(L"tone");
  level->setType(SND_XSHLEVEL);
  level->setScene(&scene);
  level->setSoundTrack(makeClip());
  require(scene.getLevelSet()->insertLevel(level), "cannot add the sound");

  TXshSoundColumn* column = new TXshSoundColumn();
  scene.getXsheet()->insertColumn(0, column);
  std::vector<TXshCell> cells;
  for (int frame = 0; frame < level->getFrameCount(); ++frame)
    cells.emplace_back(level, TFrameId(frame));
  require(column->setCells(0, int(cells.size()), cells.data()),
          "cannot place the sound clip");
  scene.getXsheet()->updateFrameCount();

  // makeSound takes the ownership of the properties
  TXsheet::SoundProperties* properties = new TXsheet::SoundProperties();
  properties->m_fromFrame              = 0;
  properties->m_toFrame                = MixedFrames;
  properties->m_frameRate              = fps;
  properties->m_isPreview              = false;
  TSoundTrack* mix;
  try {
    mix = scene.getXsheet()->makeSound(properties);
  } catch (TSoundDeviceException& error) {
    if (error.getType() != TSoundDeviceException::NoDevice) throw;
    return false;
  }
  require(mix, "no mix for a column with sound");
  const int expected = expectedSamples(MixedFrames, fps, mix->getSampleRate());
  require(mix->getSampleCount() == expected,
          "at " + std::to_string(fps) + " fps a mix of " +
              std::to_string(MixedFrames) + " frames has " +
              std::to_string(mix->getSampleCount()) + " samples at " +
              std::to_string(mix->getSampleRate()) + " Hz, not " +
              std::to_string(expected));
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication application(argc, argv);
  try {
    checkPropertiesKeepTheRate();
    for (double fps : Rates) {
      if (!checkMixLength(fps)) {
        std::cout << "soundrate: no audio output device, the mix lengths "
                     "are not checked\n";
        break;
      }
    }
  } catch (const TException& error) {
    std::cerr << "FAIL: " << ::to_string(error.getMessage()) << '\n';
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "soundrate: PASS\n";
  return 0;
}
