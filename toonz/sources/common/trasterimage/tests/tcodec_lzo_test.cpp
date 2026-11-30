// SPDX-License-Identifier: BSD-3-Clause

// TRasterCodecLZO runs the lzocompress and lzodecompress programs beside the
// executable. A raster must come back unchanged: an empty-ish one, one larger
// than the pipes that carry it (input and output must both keep moving), and
// several at once from different threads (each program inherits its own pipe
// ends only, so none waits on another's).

#include "tcodec.h"
#include "texception.h"
#include "tpixel.h"
#include "traster.h"

#include <QCoreApplication>
#include <QString>

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

// Half of the rows repeat, half are noise: both kinds of LZO output.
TRaster32P makeRaster(int lx, int ly, unsigned seed) {
  TRaster32P raster(lx, ly);
  require(raster && raster->getLx() == raster->getWrap(),
          "cannot allocate a raster");
  raster->lock();
  unsigned value = seed * 2654435761u + 1;
  for (int y = 0; y < ly; ++y) {
    TPixel32 *row = raster->pixels(y);
    for (int x = 0; x < lx; ++x) {
      if (y % 2) {
        value = value * 1664525u + 1013904223u;
        row[x] = TPixel32(value & 0xff, (value >> 8) & 0xff,
                          (value >> 16) & 0xff, value >> 24);
      } else
        row[x] = TPixel32(x & 0xff, y & 0xff, seed & 0xff, 255);
    }
  }
  raster->unlock();
  return raster;
}

void roundTrip(int lx, int ly, unsigned seed) {
  const std::string name =
      std::to_string(lx) + "x" + std::to_string(ly) + " raster";
  const TRaster32P source = makeRaster(lx, ly, seed);
  TRasterCodecLZO codec("LZO", false);
  TINT32 size = 0;
  TRasterP compressed;
  TRasterP restored;
  try {
    compressed = codec.compress(source, 1, size);
    require(compressed && size > 0, name + ": no compressed data");
    compressed->lock();
    codec.decompress(compressed->getRawData(), size, restored, false);
    compressed->unlock();
  } catch (const TException &error) {
    throw std::runtime_error(
        name + ": " + QString::fromStdWString(error.getMessage()).toStdString());
  }
  require(restored && restored->getLx() == lx && restored->getLy() == ly &&
              restored->getPixelSize() == source->getPixelSize(),
          name + ": restored with another size");
  source->lock();
  restored->lock();
  const bool same = std::memcmp(source->getRawData(), restored->getRawData(),
                                size_t(lx) * ly * source->getPixelSize()) == 0;
  restored->unlock();
  source->unlock();
  require(same, name + ": restored with other pixels");
}

void concurrentRoundTrips() {
  const int count = 4;
  std::vector<std::string> failures(count);
  std::vector<std::thread> threads;
  for (int i = 0; i < count; ++i)
    threads.emplace_back([i, &failures] {
      try {
        roundTrip(512, 512, 100 + i);
      } catch (const std::exception &error) {
        failures[i] = error.what();
      } catch (...) {
        // A TException from outside the codec call, or anything else: a
        // thread must not let it reach std::terminate.
        failures[i] = "an exception that is not a std::exception";
      }
    });
  for (std::thread &thread : threads) thread.join();
  for (const std::string &failure : failures)
    require(failure.empty(), "concurrent " + failure);
}

}  // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  try {
    roundTrip(1, 1, 1);
    // 16 MiB: far beyond a pipe's buffer in either direction.
    roundTrip(2048, 2048, 2);
    concurrentRoundTrips();
  } catch (const std::exception &error) {
    std::cerr << "tcodec_lzo_test: " << error.what() << '\n';
    return 1;
  }
  std::cout << "LZO raster codec round trips passed\n";
  return 0;
}
