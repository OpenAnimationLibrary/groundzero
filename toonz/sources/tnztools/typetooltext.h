#pragma once

#include <QImage>
#include <QList>
#include <QPainterPath>
#include <QString>

#include <functional>

// The functions are exported from tnztools for the automation sources.
#if defined(_WIN32) && defined(TNZTOOLS_EXPORTS)
#define TYPETOOLTEXT_API __declspec(dllexport)
#elif defined(_WIN32)
#define TYPETOOLTEXT_API __declspec(dllimport)
#else
#define TYPETOOLTEXT_API
#endif

class QTextDocument;

namespace TypeToolText {

constexpr int cTextHistoryLimit = 20;

enum class TypeToolTextFormat { PlainText, Markdown };

struct TypeToolFontSettings final {
  QString family;
  QString style;
  QString size;
};

struct TypeToolTextEntry final {
  QString source;
  TypeToolTextFormat format     = TypeToolTextFormat::PlainText;
  bool preserveSourceLineBreaks = true;
  TypeToolFontSettings font;
};

TYPETOOLTEXT_API QString textFormatName(TypeToolTextFormat format);
TYPETOOLTEXT_API TypeToolTextFormat textFormatFromName(const QString &name);
TYPETOOLTEXT_API QString normalizedText(QString text);
TYPETOOLTEXT_API bool sameTextEntry(const TypeToolTextEntry &first,
                                    const TypeToolTextEntry &second);

// Baseline-relative outlines in Qt coordinates (positive Y points down).
// The preview and both drawing targets consume these same paths.
struct OutlineLayout final {
  QList<QPainterPath> paths;
  QRectF bounds;
  QString plainText;
  bool supported = true;
};

TYPETOOLTEXT_API OutlineLayout
buildOutlineLayout(const TypeToolTextEntry &entry, bool vertical = false);
using LayoutInspection = std::function<void(const QTextDocument &)>;
TYPETOOLTEXT_API OutlineLayout
buildOutlineLayout(const TypeToolTextEntry &entry, bool vertical,
                   const LayoutInspection &inspection);
TYPETOOLTEXT_API QImage rasterizeOutlineLayout(const OutlineLayout &layout,
                                               QRect &bounds);
TYPETOOLTEXT_API bool saveTextSource(const QString &fileName,
                                     const QString &source, QString &error);
TYPETOOLTEXT_API QByteArray
serializeHistory(const QList<TypeToolTextEntry> &entries);
TYPETOOLTEXT_API bool deserializeHistory(const QByteArray &bytes,
                                         QList<TypeToolTextEntry> &entries,
                                         QString &error);
TYPETOOLTEXT_API QList<TypeToolTextEntry> mergeHistory(
    const QList<TypeToolTextEntry> &loaded,
    const QList<TypeToolTextEntry> &current);

}  // namespace TypeToolText
