#pragma once

// The parameter-kind registry of the FX profile: how fx.parameter.*, the
// catalog and admission read, check, write and clamp one native parameter
// type. The existing kinds are registered in automation_fx_parameter_kinds.cpp;
// a family adds its own kinds (AutomationFxFamily::parameterKinds), which are
// matched first.

#include "automation_fx_profile_types.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <string>
#include <vector>

class TDoubleParam;
class TParam;

namespace GroundzeroAutomation {

// How the keys of a parameter's curves must look.
enum class AutomationFxKeyShape {
  Any,       // keys the animation tools write
  Linear,    // linear keys with step 1 (a constraint exact on linear segments)
  Constant,  // constant keys with step 1 (seeds and holds, D-FF-1)
};

// Where a curve sits, for refusals: the parameter, the channel name
// animation.channels publishes, and the key shape the parameter keeps.
struct AutomationFxCurveScope final {
  QString parameter;
  QString channel;
  AutomationFxKeyShape keys = AutomationFxKeyShape::Any;
};

struct AutomationFxParameterKind;
struct Document;

// One fx.parameter.set or .set_key: the frame of a key, the key shape a key
// takes, the parameter's kind (automationFxEdit fills these), and the
// detached document the edit is for (null for a live edit or a check made
// without one), for kinds whose values name document entries.
struct AutomationFxEdit final {
  int frame                             = 0;
  bool key                              = false;
  AutomationFxKeyShape keys             = AutomationFxKeyShape::Any;
  const AutomationFxParameterKind* kind = nullptr;
  Document* document                    = nullptr;
};

struct AutomationFxParameterKind final {
  // The kind fx.catalog reports (SC-4 descriptor field "kind").
  const char* id;
  // Whether the kind takes a parameter by its native type; null for a kind
  // that takes only the parameters rows name.
  bool (*matches)(TParam* param);
  // The admitted JSON schema, or an empty object when the profile cannot edit
  // the parameter.
  QJsonObject (*schema)(const AutomationFxTypeProfile& profile,
                        const std::string& name, TParam* param);
  // Throws the first stored default or key outside the schema.
  void (*validateStored)(TParam* param, const QJsonObject& schema,
                         const AutomationFxCurveScope& scope);
  // Moves stored numbers into the schema; null leaves the parameter as it is.
  void (*clamp)(TParam* param, const QJsonObject& schema);
  // The native default, colors as 0..255 components; null when none.
  QJsonValue (*defaultValue)(TParam* param);
  // The value fx.parameter.* reports at frame.
  QJsonValue (*value)(TParam* param, double frame);
  // INVALID_PARAMS or OUT_OF_RANGE when a requested value leaves the schema.
  void (*validateValue)(const QJsonValue& value, const QJsonObject& schema,
                        const AutomationFxEdit& edit);
  void (*apply)(TParam* param, const QJsonValue& value,
                const AutomationFxEdit& edit);
  bool (*unchanged)(TParam* param, const QJsonValue& value,
                    const AutomationFxEdit& edit);
};

// The kind of parameter name of a type: the kind its row names, else the
// first family kind that matches its native type, else an existing kind
// (number, integer_choice, integer, enum, boolean, color, point). profile may
// be null (a type outside the profile). Null when no kind takes the parameter
// (fx.catalog reports it "unsupported").
const AutomationFxParameterKind* automationFxParameterKind(
    const AutomationFxTypeProfile* profile, const std::string& name,
    TParam* param);

// Helpers the kinds share, for family kinds that hold curves.
TDoubleParam* automationFxSetChannel(TParam* param, int index);
// Validates a curve's default, keys and speed handles against schema, and its
// key shape; a refusal names the scope's channel and the key's frame.
void automationFxValidateCurve(TDoubleParam* curve, const QJsonObject& schema,
                               const AutomationFxCurveScope& scope);
// A finite number moved to the nearest value the schema admits.
double automationFxClampedNumber(double value, const QJsonObject& schema);

}  // namespace GroundzeroAutomation
