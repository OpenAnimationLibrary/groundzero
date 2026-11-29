#include "automation.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"

#include <QJsonDocument>
#include <QSet>

namespace GroundzeroAutomation {
namespace {

// The recipe documents every family registers (AutomationFxFamily::recipes),
// in family order. Steps are atomic worker tool calls. An argument whose whole
// value is "${input.<name>}" or "${steps.<id>.<path>}" takes that input's or
// earlier result's JSON value; a path continues with dotted field names and
// array indexes. A step with "poll" is repeated until its field is terminal.
// Check frames use the input defaults. A document that does not parse, or an
// id listed twice, fails the listing rather than being dropped.
QJsonArray recipeDocuments() {
  QJsonArray parsed;
  QSet<QString> ids;
  for (const char* text : automationFxRecipeTexts()) {
    QJsonParseError error;
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray(text), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
      throw Error("internal_error", "An embedded recipe is malformed.",
                  {{"recipe_index", parsed.size()},
                   {"parse_error", error.errorString()}});
    const QString id = document.object().value("id").toString();
    if (id.isEmpty() || ids.contains(id))
      throw Error("internal_error",
                  "An embedded recipe has no id or repeats another's.",
                  {{"recipe_index", parsed.size()}, {"recipe_id", id}});
    ids.insert(id);
    parsed.append(document.object());
  }
  return parsed;
}

QJsonObject withAvailability(QJsonObject recipe) {
  QJsonArray missing;
  for (const QJsonValue& type : recipe.value("required_types").toArray())
    if (!isAutomationFxTypeAvailable(type.toString())) missing.append(type);
  recipe.insert("available", missing.isEmpty());
  recipe.insert("missing_types", missing);
  return recipe;
}

}  // namespace

QJsonValue listAutomationFxRecipes(const QJsonObject& params) {
  QJsonArray recipes;
  for (const QJsonValue& value : recipeDocuments()) {
    const QJsonObject recipe = value.toObject();
    if (params.contains("recipe_id") &&
        recipe.value("id") != params.value("recipe_id"))
      continue;
    if (params.contains("category") &&
        recipe.value("category") != params.value("category"))
      continue;
    recipes.append(withAvailability(recipe));
  }
  return QJsonObject{{"profile", automationFxProfileName()},
                     {"recipes", recipes}};
}

}  // namespace GroundzeroAutomation
