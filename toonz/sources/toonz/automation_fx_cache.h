#pragma once

// Particle caches (contract w8-particles section 4, slice S7): a bake job
// that records an admitted particle node into a cache package, the
// replacement of the node by STD_particleCacheFx, and an export job that
// writes a cache resource in another particle format. The stale-cache rule
// lives here too: a cache remembers the digest of the node it was baked from.

#include "automation.h"
#include "automation_delivery.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <optional>

class TFx;
class TXsheet;

namespace GroundzeroAutomation {

class Job;

// The longest bake, in whole frames.
constexpr int kParticleBakeMaximumFrames = 120;
// Wall-clock bound of a bake or an export job.
constexpr int kParticleCacheDeadlineMs = 600000;

QJsonArray particleOperations();
QJsonValue executeParticles(Context& context, const QString& method,
                            const QJsonObject& params);

// The files of a completed particle_export job of this process, in the form
// delivery.publish copies; empty when `job` is not one.
//
// Throws:
//   Error: artifacts_unavailable when the job has not completed.
std::optional<RenderedOutput> particleExportOutput(const Job& job);

// SHA-256 of the canonical snapshot of a particle effect: its type, version
// and every parameter value and key, and its Texture1 column (each exposed
// drawing's level, frame and content digest, never the level's file path, which
// a package rebases; and the column's placement at each row). Equal digests
// mean the node would bake the same package.
QString automationParticleSourceDigest(TXsheet* sheet, TFx* effect);

// A cache effect whose source node changed after the bake (w8-particles D-PT-4).
struct AutomationParticleStale final {
  // The source's column node, and its native fx id as the package recorded it.
  TFx* source = nullptr;
  QString sourceFxId;
  QString bakedDigest;
  QString currentDigest;
};

// Whether the cache effect `cache` was baked from a node of its sheet that has
// changed since; empty when it is current, names no source, or its source is
// no longer in the sheet.
std::optional<AutomationParticleStale> automationParticleCacheStale(TFx* cache);

}  // namespace GroundzeroAutomation
