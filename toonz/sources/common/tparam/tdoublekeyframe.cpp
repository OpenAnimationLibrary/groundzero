

#include "tdoublekeyframe.h"
#include "tstream.h"
#include "tconvert.h"
#include "tunit.h"

namespace {
// The scene stream writes the degree sign of a unit name as the six characters
// \u00b0, so the file holds ASCII only; loadData reads them back as the sign,
// which is the name the unit extensions answer to.
const std::string &degreeSign() {
  static const std::string sign = QString::fromStdWString(L"\u00b0").toStdString();
  return sign;
}
const char *const degreeEscape = "\\u00b0";

// Older scenes may supply the degree sign as Latin-1 or MacRoman.
std::string sceneUnitName(const std::string &name) {
  if (name == degreeSign() || name == "\xB0" || name == "\xA1")
    return degreeEscape;
  return name;
}
}  // namespace

TDoubleKeyframe::TDoubleKeyframe(double frame, double value)
    : m_type(Linear)
    , m_prevType(None)
    , m_frame(frame)
    , m_value(value)
    , m_step(1)
    , m_isKeyframe(false)
    , m_speedIn()
    , m_speedOut()
    , m_linkedHandles(true)
    , m_expressionText("")
    , m_fileParams()
    , m_similarShapeOffset(0)
    , m_unitName("") {}

TDoubleKeyframe::~TDoubleKeyframe() {}

void TDoubleKeyframe::saveData(TOStream &os) const {
  static std::map<TDoubleKeyframe::Type, std::string> typeCodes;
  if (typeCodes.empty()) {
    typeCodes[None]                = "n";
    typeCodes[Constant]            = "C";
    typeCodes[Linear]              = "L";
    typeCodes[Exponential]         = "Exp";
    typeCodes[SpeedInOut]          = "S";
    typeCodes[EaseInOut]           = "E";
    typeCodes[EaseInOutPercentage] = "Ep";
    typeCodes[Expression]          = "Ex";
    typeCodes[File]                = "F";
    typeCodes[SimilarShape]        = "SimShape";
  };
  std::map<std::string, std::string> attr;
  if (!m_linkedHandles) attr["lnk"] = "no";
  if (m_step > 1) attr["step"]      = std::to_string(m_step);
  // A similar-shape key has no unit in its body, which older editors read to
  // the end tag; an attribute they skip keeps the unit its text was written in
  if (m_type == SimilarShape && m_unitName != "")
    attr["unit"] = sceneUnitName(m_unitName);
  const bool seExpr = m_expressionText.compare(0, 8, "seexpr1:") == 0 &&
                      (m_type == Expression || m_type == SimilarShape);
  const std::string expression = seExpr ? m_expressionText.substr(8)
                                       : m_expressionText;
  // Older readers reject the new tag, rather than interpreting SeExpr source
  // using the native expression grammar and changing the animation silently.
  os.openChild(seExpr ? (m_type == Expression ? "SeExpr1" : "SeExprShape1")
                      : typeCodes[m_type], attr);
  switch (m_prevType) {
  case Linear:
    os.child("prev") << m_value;
    break;
  case SpeedInOut:
    os.child("prev") << m_value << m_speedIn.x << m_speedIn.y;
    break;
  case EaseInOut:
  case EaseInOutPercentage:
    os.child("prev") << m_value << m_speedIn.x;
    break;
  default:
    break;
  }
  std::string unitName = m_unitName != "" ? m_unitName : "default";
  unitName = sceneUnitName(unitName);
  switch (m_type) {
  case Constant:
  case Exponential:
  case Linear:
    os << m_frame << m_value;
    break;
  case SpeedInOut:
    os << m_frame << m_value << m_speedOut.x << m_speedOut.y;
    break;
  case EaseInOut:
  case EaseInOutPercentage:
    os << m_frame << m_value << m_speedOut.x;
    break;
  case Expression:
    os << m_frame << expression << unitName;
    break;
  case SimilarShape:
    os << m_frame << m_value << expression << m_similarShapeOffset;
    break;
  case File:
    os << m_frame << m_fileParams.m_path << m_fileParams.m_fieldIndex
       << unitName;
    break;
  default:
    break;
  }
  os.closeChild();
}

void TDoubleKeyframe::loadData(TIStream &is) {
  static std::map<std::string, TDoubleKeyframe::Type> typeCodes;
  if (typeCodes.empty()) {
    typeCodes["n"]        = None;
    typeCodes["C"]        = Constant;
    typeCodes["L"]        = Linear;
    typeCodes["Exp"]      = Exponential;
    typeCodes["S"]        = SpeedInOut;
    typeCodes["E"]        = EaseInOut;
    typeCodes["Ep"]       = EaseInOutPercentage;
    typeCodes["Ex"]       = Expression;
    typeCodes["F"]        = File;
    typeCodes["SimShape"] = SimilarShape;
    typeCodes["SeExpr1"] = Expression;
    typeCodes["SeExprShape1"] = SimilarShape;
  };

  std::string tagName;
  // The caller reads keyframes until the end tag: anything else here (text)
  // would be read again forever
  if (!is.matchTag(tagName)) throw TException("expected a keyframe tag");
  const bool seExpr = tagName == "SeExpr1" || tagName == "SeExprShape1";
  std::map<std::string, TDoubleKeyframe::Type>::iterator it =
      typeCodes.find(tagName);
  if (it == typeCodes.end()) {
    throw TException(tagName + " : unexpected tag");
  }
  m_type = it->second;
  is.getTagParam("step", m_step);
  std::string lnkValue;
  if (is.getTagParam("lnk", lnkValue) && lnkValue == "no")
    m_linkedHandles = false;
  std::string similarShapeUnit;
  is.getTagParam("unit", similarShapeUnit);
  if (is.matchTag(tagName)) {
    if (tagName != "prev") throw TException(tagName + " : unexpected tag");

    is >> m_value;
    if (!is.eos()) {
      is >> m_speedIn.x;
      if (!is.eos()) is >> m_speedIn.y;
    }
    if (!is.matchEndTag()) throw TException(tagName + " : missing endtag");
  }
  double dummy0, dummy1;
  switch (m_type) {
  case Constant:
  case Linear:
  case Exponential:
    is >> m_frame >> m_value;
    break;
  case SpeedInOut:
    is >> m_frame >> m_value >> m_speedOut.x >> m_speedOut.y;
    if (!is.eos())
      is >> dummy0 >>
          dummy1;  // old and wrong format. used only during the 6.0 release
    break;
  case EaseInOut:
  case EaseInOutPercentage:
    is >> m_frame >> m_value >> m_speedOut.x;
    if (!is.eos())
      is >> dummy0;  // old and wrong format. used only during the 6.0 release
    break;
  case Expression:
    is >> m_frame >> m_expressionText >> m_unitName;
    break;
  case SimilarShape:
    is >> m_frame >> m_value >> m_expressionText >> m_similarShapeOffset;
    m_unitName = similarShapeUnit;
    break;
  case File:
    is >> m_frame >> m_fileParams.m_path >> m_fileParams.m_fieldIndex >>
        m_unitName;
    break;
  default:
    break;
  }
  if (!is.matchEndTag()) throw TException(tagName + " : missing endtag");
  if (seExpr) m_expressionText = "seexpr1:" + m_expressionText;
  if (m_unitName == "default")
    m_unitName = "";
  else if (m_unitName == degreeEscape)
    m_unitName = degreeSign();
  m_isKeyframe                            = true;
}
