#pragma once

#include "automation_fx_parameter_kinds.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <string>
#include <vector>

class TFx;
class TParam;

namespace GroundzeroAutomation {

// A parameter whose value, scaled by the render, pads the effect's input.
struct AutomationFxExtent final {
  std::string parameter;
  double coefficient;
  double maximumPixels;
};

QString automationFxProfileName();
// Admitted native types in catalog order.
const QStringList& automationFxProfileTypes();

// The admitted JSON schema of one parameter, or an empty object when the
// parameter kind is not editable.
QJsonObject automationFxParameterSchema(TFx* fx, TParam* param,
                                        const std::string& name);
// The admitted number schema of one channel of a parameter: component is the
// index of a point or color channel, or -1 for a scalar. Color channels are
// native fractions 0..1. Empty when the parameter is not editable.
QJsonObject automationFxChannelSchema(TFx* fx, TParam* param,
                                      const std::string& name, int component);
// The keys a parameter's curves keep: linear with step 1 when a constraint of
// the type reads it, constant with step 1 for seeds and holds, else any.
AutomationFxKeyShape automationFxKeyShape(TFx* fx, const std::string& name);
// One fx.parameter.set (key false) or .set_key at frame of a parameter of an
// admitted type, with the parameter's kind.
AutomationFxEdit automationFxEdit(TFx* fx, const QString& name, int frame,
                                  bool key);
// The kind of a parameter of fx (its row's named kind, else by native type);
// null when no kind takes it.
const AutomationFxParameterKind* automationFxKindOf(TFx* fx, TParam* param,
                                                    const std::string& name);
// Whether the profile hides a parameter of an admitted type from
// fx.parameter.*; admission still validates it.
bool automationFxHiddenParameter(TFx* fx, const std::string& name);
// The tool that alone writes a private parameter of an admitted type (the
// Deformer Stack's weight paintings), or null for a public parameter.
// fx.parameter.* neither lists nor sets private parameters.
const char* automationFxPrivateWriter(TFx* fx, const std::string& name);
// The SC-4 descriptor fields of one parameter, beside its schema: kind,
// default (native units; colors as 0..255 components), bounds {admitted,
// native, slider, source}, measure, unit (as animation.channels names it),
// and for menus their choices {id, label} with label_is_identity false.
QJsonObject automationFxParameterFacts(TFx* fx, TParam* param,
                                       const std::string& name);
// Throws INVALID_PARAMS or OUT_OF_RANGE when a number leaves its schema.
void validateAutomationFxNumber(const QJsonValue& value,
                                const QJsonObject& schema);
// Validates the native type, version, every parameter default and key, and
// the cross-parameter constraints. Throws the first violation as an Error.
void validateAutomationFxProfile(TFx* fx);
// For a stored effect of an admitted type at its profile version, lists the
// parameters (and constraints) outside their authoring ranges and returns
// true; returns false when the type or version is not admitted.
bool automationFxProfileViolations(TFx* fx, QStringList& violations);
// Moves every stored number of an effect of an admitted type and version into
// its authoring range: defaults and key values of scalar and point curves, and
// integer parameters. Animation shapes and enumerations are left unchanged.
void clampAutomationFxValues(TFx* fx);

// Per-type profile facts for fx.catalog, fx.graph and render preflight.
QJsonObject automationFxProfileDescription(const QString& type);
QJsonArray automationFxProfileDiagnostics(TFx* fx);
// Whether fx's Source chain (port 0, upstream) reaches a level column holding
// a Toonz raster or vector level: palette-aware effects act only there
// (w8-fx-families section 4). Implemented by the titles family.
bool automationFxToonzLevelSourceReached(TFx* fx);
// The font diagnostics of a type that depends on "font": FONT_UNAVAILABLE when
// the Text effect's stored family or style is not installed, FONT_SUBSTITUTED
// when the platform draws another family than the one asked for (Time Code's
// is hard-coded). Implemented by the titles family.
QJsonArray automationFxFontDiagnostics(TFx* fx);
// Why fx's font cannot render on this host: {family, style, field} of a stored
// family or style that is not installed, or an empty object. Render preflight
// missing_font refuses on it.
QJsonObject automationFxMissingFont(TFx* fx);
// The dependency names fx.graph diagnoses (each has a diagnostics function).
std::vector<std::string> automationFxDiagnosedDependencies();
std::vector<AutomationFxExtent> automationFxExtents(const std::string& type);
// Whether fx.catalog lists the type's parameters only when a call names it
// (the deformers, whose parameter lists are long).
bool automationFxParametersOnRequest(const std::string& type);
// The named render preflight checks of an admitted type, in table order.
std::vector<std::string> automationFxPreflightChecks(const std::string& type);
// Whether the live FX tools create and edit the type (the table's live flag).
bool automationFxTypeLive(const std::string& type);
// Whether a link may feed `port` of an effect of `type`: false for a port
// its table row refuses (refusedPort); true for every other port and type.
bool automationFxPortAdmitted(const std::string& type, const std::string& port);
// How many ports a dynamic port group of an admitted type may hold through
// fx.port_group.set; 0 when the worker does not edit that group.
int automationFxMaxGroupPorts(const std::string& type);
// How many ports fx.port_group.set may give the dynamic group with that
// prefix of an admitted type: automationFxMaxGroupPorts, except that a
// particle node takes one Texture port and no Control port, and a cache
// effect one Artwork port and no Placement port (w8-particles sections 3 and
// 4). 0 when the worker does not edit the group.
int automationFxPortGroupMaximum(const std::string& type,
                                 const std::string& prefix);
// The replay class of one particle node (w8-particles section 2) and the
// conditions that keep it from random_access. Derived, never stored.
// Implemented by the particles family.
struct AutomationFxParticleReplay final {
  bool randomAccess = false;
  QStringList failed;
};
AutomationFxParticleReplay automationFxParticleReplay(TFx* fx);
// PARTICLE_SEQUENTIAL_REPLAY for a sequential particle node. Implemented by
// the particles family.
QJsonArray automationFxParticleDiagnostics(TFx* fx);
// PARTICLE_CACHE_STALE for a particle cache effect whose source node changed
// after the bake. Implemented by automation_fx_cache.cpp.
QJsonArray automationFxParticleCacheDiagnostics(TFx* fx);
// The fx_provenance row of a rendered effect: type, version, the replay
// class and the seeds from the table ({name: value}, or {name: [[frame,
// value], ...]} when keyed).
QJsonObject automationFxProvenance(TFx* fx);

}  // namespace GroundzeroAutomation
