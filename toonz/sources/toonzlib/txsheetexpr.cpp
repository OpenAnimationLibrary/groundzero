

// TnzCore includes
#include "tconvert.h"

// TnzBase includes
#include "tdoubleparam.h"
#include "texception.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "texpression.h"
#include "tparser.h"
#include "tfx.h"
#include "tzeraryfx.h"
#include "tcolumnset.h"

#include "tw/stringtable.h"
#include "tunit.h"

// TnzLib includes
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobject.h"
#include "toonz/fxdag.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"

// Boost includes
#include "boost/noncopyable.hpp"

// Qt includes
#include <QString>
#include <QRegularExpression>

#include "toonz/txsheetexpr.h"

#include <algorithm>
#include <memory>
#include <vector>

using namespace TSyntax;

//******************************************************************************
//    Local namespace  stuff
//******************************************************************************

namespace {

//===================================================================

// The curves this thread is reading through a reference, innermost last. An
// expression that reaches itself through its references (peg1.rot = peg2.rot +
// 1 with peg2.rot = peg1.rot + 1) would otherwise recurse until the stack is
// gone, and a stack overflow is no C++ exception for the checked evaluation
// to report. cycle() reads the owner's own earlier frames without a reference,
// so it does not meet this list.
thread_local std::vector<const TDoubleParam *> activeReferences;

class ActiveReference {
public:
  // Throws a TException when the curve is already being read: the
  // expression depends on itself
  explicit ActiveReference(const TDoubleParam *param) {
    if (std::find(activeReferences.begin(), activeReferences.end(), param) !=
        activeReferences.end())
      throw TException("Expression refers to itself");
    activeReferences.push_back(param);
  }
  ~ActiveReference() { activeReferences.pop_back(); }
  ActiveReference(const ActiveReference &)            = delete;
  ActiveReference &operator=(const ActiveReference &) = delete;
};

//===================================================================

class ParamDependencyFinder final : public TSyntax::CalculatorNodeVisitor {
  TDoubleParam *m_possiblyDependentParam;
  bool m_found;
  QSet<TDoubleParam *> m_visited;

public:
  ParamDependencyFinder(TDoubleParam *possiblyDependentParam)
      : m_possiblyDependentParam(possiblyDependentParam), m_found(false) {}

  bool enter(TDoubleParam *param) {
    if (param == m_possiblyDependentParam) m_found = true;
    // Column insertion/removal can leave a cyclic graph until all reference
    // texts have been remapped. Visit each curve once while still searching
    // the other branches for the requested dependency.
    if (m_found || m_visited.contains(param)) return false;
    m_visited.insert(param);
    return true;
  }

  bool found() const { return m_found; }
};

//===================================================================
/*
class ColumnReferenceFinder final : public TSyntax::CalculatorNodeVisitor {
  QSet<int> m_indices;

public:
  ColumnReferenceFinder() {}

  void registerColumnIndex(int columnIndex) { m_indices.insert(columnIndex); }

  QSet<int> indices() const { return m_indices; }
};
*/
//===================================================================

class ParamReferenceFinder final : public TSyntax::CalculatorNodeVisitor {
  QSet<TDoubleParam *> m_refParams;
  QSet<int> m_columnIndices;
  int m_referenceCount = 0;
  bool m_hasOffsetLayers = false;

public:
  ParamReferenceFinder() {}

  void registerRefParam(TDoubleParam *param, bool hasOffsetLayers = false) {
    m_refParams.insert(param);
    ++m_referenceCount;
    m_hasOffsetLayers = m_hasOffsetLayers || hasOffsetLayers;
  }
  void registerColumnIndex(int columnIndex) {
    m_columnIndices.insert(columnIndex);
  }

  QSet<int> columnIndices() const { return m_columnIndices; }
  QSet<TDoubleParam *> refParams() const { return m_refParams; }
  int referenceCount() const { return m_referenceCount; }
  bool hasOffsetLayers() const { return m_hasOffsetLayers; }
};

//===================================================================
//
// Calculator Nodes
//
//-------------------------------------------------------------------

class ParamCalculatorNode : public CalculatorNode,
                            public TParamObserver,
                            public boost::noncopyable {
  std::unique_ptr<CalculatorNode> m_frame;

protected:
  TDoubleParamP m_param;

  // For a channel of a stage object: the offset layers of the object, whose
  // weighted offsets are part of the value of the channel. See
  // TStageObject::OffsetLayer.
  std::shared_ptr<const TStageObject::OffsetLayers> m_offsets;
  TStageObject::Channel m_channel;

public:
  ParamCalculatorNode(
      Calculator *calculator, const TDoubleParamP &param,
      std::unique_ptr<CalculatorNode> frame,
      const std::shared_ptr<const TStageObject::OffsetLayers> &offsets =
          nullptr,
      TStageObject::Channel channel = TStageObject::T_ChannelCount)
      : CalculatorNode(calculator)
      , m_param(param)
      , m_frame(std::move(frame))
      , m_offsets(offsets)
      , m_channel(channel) {
    param->addObserver(this);
  }

  ~ParamCalculatorNode() { m_param->removeObserver(this); }

  // The curves of the offset layers are part of the value of the channel, so
  // the expressions in them are dependencies too
  void acceptOffsets(ParamDependencyFinder &pdf,
                     TSyntax::CalculatorNodeVisitor &visitor) {
    if (!m_offsets) return;
    for (const TStageObject::OffsetLayer &layer : m_offsets->m_layers) {
      TDoubleParam *curves[] = {layer.m_weight.getPointer(),
                                layer.m_channels[m_channel].getPointer()};
      for (TDoubleParam *curve : curves) {
        if (!curve || pdf.found()) continue;
        if (pdf.enter(curve)) curve->accept(visitor);
      }
    }
  }

  double compute(double vars[3]) const override {
    double frame = m_frame->compute(vars) - 1;
    const ActiveReference active(m_param.getPointer());
    double value = m_param->getValue(frame);
    if (m_offsets && !m_offsets->m_layers.empty())
      value += m_offsets->getOffset(m_channel, frame);
    TMeasure *measure = m_param->getMeasure();
    if (measure) {
      const TUnit *unit = measure->getCurrentUnit();
      if (unit) value = unit->convertTo(value);
    }
    return value;
  }

  void accept(TSyntax::CalculatorNodeVisitor &visitor) override {
    ParamReferenceFinder *prf = dynamic_cast<ParamReferenceFinder *>(&visitor);
    if (prf) {
      prf->registerRefParam(m_param.getPointer(),
                            m_offsets && !m_offsets->m_layers.empty());
      return;
    }

    ParamDependencyFinder *pdf =
        dynamic_cast<ParamDependencyFinder *>(&visitor);
    if (pdf) {
      if (pdf->enter(m_param.getPointer())) m_param->accept(visitor);
      // Offset layers belong to this reference's stage object, so a shared
      // base curve does not make another object's offsets redundant.
      acceptOffsets(*pdf, visitor);
    }
  }

  void onChange(const TParamChange &paramChange) override {
    // The referenced parameter changed. This means the parameter owning the
    // expression this node is part of, changes too.

    // A param change is thus propagated for this parameter, with the 'keyframe'
    // parameter turned off - since no keyframe value is actually altered.

    if (TDoubleParam *ownerParam = getCalculator()->getOwnerParameter()) {
      const std::set<TParamObserver *> &observers = ownerParam->observers();

      TParamChange propagatedChange(ownerParam, 0, 0, false,
                                    paramChange.m_dragging,
                                    paramChange.m_undoing);

      std::set<TParamObserver *>::const_iterator ot, oEnd = observers.end();
      for (ot = observers.begin(); ot != oEnd; ++ot)
        (*ot)->onChange(propagatedChange);
    }
  }

  bool hasReference() const override { return true; }
};

// ParamCalculatorNode subclass to monitor referenced columns
class ColumnParamCalculatorNode final : public ParamCalculatorNode {
  int m_columnIndex;

public:
  ColumnParamCalculatorNode(
      Calculator *calculator, const TDoubleParamP &param,
      std::unique_ptr<CalculatorNode> frame, int columnIndex,
      const std::shared_ptr<const TStageObject::OffsetLayers> &offsets =
          nullptr,
      TStageObject::Channel channel = TStageObject::T_ChannelCount)
      : ParamCalculatorNode(calculator, param, std::move(frame), offsets,
                            channel)
      , m_columnIndex(columnIndex) {}

  void accept(TSyntax::CalculatorNodeVisitor &visitor) override {
    ParamReferenceFinder *prf = dynamic_cast<ParamReferenceFinder *>(&visitor);
    if (prf) {
      prf->registerRefParam(m_param.getPointer(),
                            m_offsets && !m_offsets->m_layers.empty());
      prf->registerColumnIndex(m_columnIndex);
      return;
    }

    ParamDependencyFinder *pdf =
        dynamic_cast<ParamDependencyFinder *>(&visitor);
    if (pdf) {
      if (pdf->enter(m_param.getPointer())) m_param->accept(visitor);
      acceptOffsets(*pdf, visitor);
    }
  }
};

//-------------------------------------------------------------------

class XsheetDrawingCalculatorNode final : public CalculatorNode,
                                          public boost::noncopyable {
  TXsheet *m_xsh;
  int m_columnIndex;

  std::unique_ptr<CalculatorNode> m_frame;

public:
  XsheetDrawingCalculatorNode(Calculator *calc, TXsheet *xsh, int columnIndex,
                              std::unique_ptr<CalculatorNode> frame)
      : CalculatorNode(calc)
      , m_xsh(xsh)
      , m_columnIndex(columnIndex)
      , m_frame(std::move(frame)) {}

  double compute(double vars[3]) const override {
    // The frame of an expression counts from 1, the rows of the sheet from 0,
    // as in the channel references (ParamCalculatorNode)
    double f = m_frame->compute(vars) - 1;
    int i    = tfloor(f);
    f        = f - (double)i;
    TXshCell cell;
    cell     = m_xsh->getCell(i, m_columnIndex);
    int d0   = cell.isEmpty() ? 0 : cell.m_frameId.getNumber();
    cell     = m_xsh->getCell(i + 1, m_columnIndex);
    int d1   = cell.isEmpty() ? 0 : cell.m_frameId.getNumber();
    double d = (1 - f) * d0 + f * d1;
    return d;
  }

  void accept(TSyntax::CalculatorNodeVisitor &visitor) override {
    ParamReferenceFinder *prf = dynamic_cast<ParamReferenceFinder *>(&visitor);
    if (prf) prf->registerColumnIndex(m_columnIndex);
  }

  bool hasReference() const override { return true; }
};

//===================================================================
//
// Patterns
//
//-------------------------------------------------------------------

class XsheetReferencePattern final : public Pattern {
  TXsheet *m_xsh;

public:
  XsheetReferencePattern(TXsheet *xsh) : m_xsh(xsh) {
    setDescription(std::string("object.action\nTransformation reference\n") +
                   "object can be: tab, table, cam<n>, camera<n>, col<n>, "
                   "peg<n>, pegbar<n>\n" +
                   "action can be: "
                   "ns,ew,rot,ang,angle,z,zdepth,sx,sy,sc,scale,scalex,scaley,"
                   "path,pos,shx,shy");
  }

  TStageObjectId matchObjectName(const Token &token) const {
    std::string s = toLower(token.getText());
    int len       = (int)s.length(), i, j;
    for (i = 0; i < len && isascii(s[i]) && isalpha(s[i]); i++) {
    }
    if (i == 0) return TStageObjectId::NoneId;
    std::string a = s.substr(0, i);
    int index     = 0;
    for (j = i; j < len && isascii(s[j]) && isdigit(s[j]); j++)
      index = index * 10 + (s[j] - '0');
    if (j < len) return TStageObjectId::NoneId;
    if (i == j) index = -1;
    if ((a == "table" || a == "tab") && index < 0)
      return TStageObjectId::TableId;
    else if (a == "col" && index >= 1)
      return TStageObjectId::ColumnId(index - 1);
    else if ((a == "cam" || a == "camera") && index >= 1)
      return TStageObjectId::CameraId(index - 1);
    else if ((a == "peg" || a == "pegbar") && index >= 1)
      return TStageObjectId::PegbarId(index - 1);
    else
      return TStageObjectId::NoneId;
  }

  TStageObjectId matchExistingObjectName(const Token &token) const {
    TStageObjectId objId = matchObjectName(token);
    if (objId != TStageObjectId::NoneId &&
        m_xsh->getStageObjectTree()->getStageObject(objId, false))
      return objId;
    else
      return TStageObjectId::NoneId;
  }

  // The volume curve of a sound column, or null
  TDoubleParam *volumeCurve(const TStageObjectId &id) const {
    if (!id.isColumn()) return nullptr;
    TXshColumn *column     = m_xsh->getColumn(id.getIndex());
    TXshSoundColumn *sound = column ? column->getSoundColumn() : nullptr;
    return sound ? sound->getVolumeCurve() : nullptr;
  }

  TStageObject::Channel matchChannelName(const Token &token) const {
    std::string s = toLower(token.getText());
    if (s == "amrx") return TStageObject::T_RotationX;
    if (s == "amry") return TStageObject::T_RotationY;
    if (s == "amsz") return TStageObject::T_ScaleZ;
    if (s == "amcz") return TStageObject::T_CenterZ;
    if (s == "y" || s == "ns")
      return TStageObject::T_Y;
    else if (s == "x" || s == "ew")
      return TStageObject::T_X;
    else if (s == "rot" || s == "ang" || s == "angle")
      return TStageObject::T_Angle;
    else if (s == "z" || s == "zdepth")
      return TStageObject::T_Z;
    else if (s == "sx" || s == "scalex" || s == "xscale" || s == "xs" ||
             s == "sh" || s == "scaleh" || s == "hscale" || s == "hs")
      return TStageObject::T_ScaleX;
    else if (s == "sy" || s == "scaley" || s == "yscale" || s == "ys" ||
             s == "sv" || s == "scalev" || s == "vscale" || s == "vs")
      return TStageObject::T_ScaleY;
    else if (s == "sc" || s == "scale")
      return TStageObject::T_Scale;
    else if (s == "path" || s == "pos")
      return TStageObject::T_Path;
    else if (s == "shearx" || s == "shx" || s == "shearh" || s == "shh")
      return TStageObject::T_ShearX;
    else if (s == "sheary" || s == "shy" || s == "shearv" || s == "shv")
      return TStageObject::T_ShearY;
    else if (s == "rotx" || s == "angx" || s == "rotationx" || s == "anglex")
      return TStageObject::T_RotX;
    else if (s == "roty" || s == "angy" || s == "rotationy" || s == "angley")
      return TStageObject::T_RotY;
    else if (s == "focus" || s == "focusz")
      return TStageObject::T_FocusZ;
    else if (s == "aperture")
      return TStageObject::T_Aperture;
    else
      return TStageObject::T_ChannelCount;
  }

  bool expressionExpected(
      const std::vector<Token> &previousTokens) const override {
    return previousTokens.size() == 4;
  }
  bool matchToken(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    int i = (int)previousTokens.size();
    if (i == 0)
      return matchExistingObjectName(token) != TStageObjectId::NoneId;
    else if ((i == 1 && token.getText() == ".") ||
             (i == 3 && token.getText() == "(") ||
             (i == 5 && token.getText() == ")"))
      return true;
    else if (i == 2) {
      if (matchChannelName(token) < TStageObject::T_ChannelCount)
        return true;
      else if (toLower(token.getText()) == "volume")
        // the volume of a sound column, which the Function Editor shows
        // with the column's channels
        return volumeCurve(matchExistingObjectName(previousTokens[0])) !=
               nullptr;
      else
        return token.getText() == "cell" &&
               matchExistingObjectName(previousTokens[0]).isColumn();
    } else
      return false;
  }
  bool isFinished(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    return previousTokens.size() >= 6;
  }
  bool isComplete(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    return previousTokens.size() >= 6 || previousTokens.size() == 3;
  }
  TSyntax::TokenType getTokenType(const std::vector<Token> &previousTokens,
                                  const Token &token) const override {
    return TSyntax::Operator;
  }

  void getAcceptableKeywords(
      std::vector<std::string> &keywords) const override {
    keywords.insert(keywords.end(),
                    {"table", "tab", "col", "cam", "camera", "peg", "pegbar"});
  }

  void createNode(Calculator *calc, std::vector<CalculatorNode *> &stack,
                  const std::vector<Token> &tokens) const override {
    assert(tokens.size() >= 3);

    std::unique_ptr<CalculatorNode> frameNode(
        (tokens.size() == 6) ? popNode(stack)
                             : new VariableNode(calc, CalculatorNode::FRAME));

    TStageObjectId objectId = matchObjectName(tokens[0]);

    std::string field = toLower(tokens[2].getText());
    if (field == "volume") {
      if (TDoubleParam *curve = volumeCurve(objectId))
        stack.push_back(
            new ParamCalculatorNode(calc, curve, std::move(frameNode)));
    } else if (field == "cell" || field == "cel" || field == "cels") {
      int columnIndex = objectId.getIndex();
      stack.push_back(new XsheetDrawingCalculatorNode(calc, m_xsh, columnIndex,
                                                      std::move(frameNode)));
    } else {
      // do not create object if it does not exist
      TStageObject *object =
          m_xsh->getStageObjectTree()->getStageObject(objectId, false);
      if (!object) return;
      TStageObject::Channel channelName = matchChannelName(tokens[2]);
      TDoubleParam *channel             = object->getParam(channelName);
      if (channel) {
        // The expression sees the effective value of the channel
        std::shared_ptr<const TStageObject::OffsetLayers> offsets;
        if (TStageObject::isOffsetChannel(channelName))
          offsets = object->getOffsetLayers();
        if (objectId.isColumn())
          stack.push_back(new ColumnParamCalculatorNode(
              calc, channel, std::move(frameNode), objectId.getIndex(), offsets,
              channelName));
        else
          stack.push_back(new ParamCalculatorNode(
              calc, channel, std::move(frameNode), offsets, channelName));
      }
    }
  }
};

//-------------------------------------------------------------------

class FxReferencePattern final : public Pattern {
  TXsheet *m_xsh;

public:
  FxReferencePattern(TXsheet *xsh) : m_xsh(xsh) {}

  TFx *getFx(const Token &token) const {
    TFx *fx =
        m_xsh->getFxDag()->getFxById(::to_wstring(toLower(token.getText())));
    // removed fx cannot be referenced
    if (!fx)
      return nullptr;
    else if (fx->isZerary()) {
      TZeraryFx *zFx = dynamic_cast<TZeraryFx *>(fx);
      // For now we cannot use zFx->getColumnFx()->getColumnIndex() < 0 to check
      // existence of the column. See a comment in tcolumnset.h for details.
      if (!zFx || !zFx->getColumnFx()->getXshColumn()->inColumnsSet())
        return nullptr;
    } else if (!m_xsh->getFxDag()->getInternalFxs()->containsFx(fx))
      return nullptr;
    return fx;
  }
  TParam *getParam(const TFx *fx, const Token &token) const {
    int i;
    for (i = 0; i < fx->getParams()->getParamCount(); i++) {
      TParam *param         = fx->getParams()->getParam(i);
      std::string paramName = ::to_string(
          TStringTable::translate(fx->getFxType() + "." + param->getName()));
      int i = paramName.find_first_of(" -");
      while (i != std::string::npos) {
        paramName.erase(i, 1);
        i = paramName.find_first_of(" -");
      }
      std::string paramNameToCheck = token.getText();
      if (paramName == paramNameToCheck ||
          toLower(paramName) == toLower(paramNameToCheck))
        return param;

      // in case the parameter has ui label
      // ( parameters of plugin fxs and intensity of GlobalControllableFx)
      if (param->hasUILabel()) {
        paramName = param->getUILabel();
        int i     = paramName.find_first_of(" -");
        while (i != std::string::npos) {
          paramName.erase(i, 1);
          i = paramName.find_first_of(" -");
        }
        if (paramName == paramNameToCheck ||
            toLower(paramName) == toLower(paramNameToCheck))
          return param;
      }
    }
    return 0;
  }
  TParam *getLeafParam(const TFx *fx, const TParamSet *paramSet,
                       const Token &token) const {
    int i;
    for (i = 0; i < paramSet->getParamCount(); i++) {
      TParam *param         = paramSet->getParam(i).getPointer();
      std::string paramName = param->getName();
      int i                 = paramName.find(" ");
      while (i != std::string::npos) {
        paramName.erase(i, 1);
        i = paramName.find(" ");
      }
      std::string paramNameToCheck = token.getText();
      if (paramName == paramNameToCheck ||
          toLower(paramName) == toLower(paramNameToCheck))
        return param;
    }
    return 0;
  }
  // The curve the tokens name: a double parameter, or a double leaf of a
  // parameter set (a color, a point). Null for anything else: a reference
  // only completes where it names a curve, as every pattern that completes
  // pushes exactly one node.
  TDoubleParam *getChannel(const std::vector<Token> &tokens) const {
    if (tokens.size() < 5) return nullptr;
    TFx *fx = getFx(tokens[2]);
    if (!fx) return nullptr;
    TParam *param       = getParam(fx, tokens[4]);
    TParamSet *paramSet = dynamic_cast<TParamSet *>(param);
    if (!paramSet) return dynamic_cast<TDoubleParam *>(param);
    if (tokens.size() < 7 || tokens[5].getText() != ".") return nullptr;
    return dynamic_cast<TDoubleParam *>(getLeafParam(fx, paramSet, tokens[6]));
  }
  bool namesParamSet(const std::vector<Token> &previousTokens) const {
    TFx *fx = getFx(previousTokens[2]);
    return fx &&
           dynamic_cast<TParamSet *>(getParam(fx, previousTokens[4])) != nullptr;
  }
  std::string getFirstKeyword() const override { return "fx"; }
  bool expressionExpected(
      const std::vector<Token> &previousTokens) const override {
    return !previousTokens.empty() && previousTokens.back().getText() == "(";
  }
  bool matchToken(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    int i         = (int)previousTokens.size();
    std::string s = toLower(token.getText());
    if (i == 0 && s == "fx")
      return true;
    else if (i == 1)
      return s == ".";
    else if (i & 1) {
      if (previousTokens[i - 2].getText() == "(") return s == ")";
      // fx . id . parameter: a curve takes its frame, a set names a leaf
      if (i == 3) return s == ".";
      if (i == 5) return s == (namesParamSet(previousTokens) ? "." : "(");
      // fx . id . set . leaf (
      return i == 7 && s == "(";
    } else if (i == 2) {
      // nome fx
      return getFx(token) != 0;
    } else if (i == 4) {
      TFx *fx = getFx(previousTokens[2]);
      if (!fx) return false;
      // A parameter that is neither a curve nor a set of curves has no value
      // to read
      TParam *param = getParam(fx, token);
      return dynamic_cast<TDoubleParam *>(param) != nullptr ||
             dynamic_cast<TParamSet *>(param) != nullptr;
    } else if (i == 6) {
      TFx *fx = getFx(previousTokens[2]);
      if (!fx) return false;
      TParamSet *paramSet =
          dynamic_cast<TParamSet *>(getParam(fx, previousTokens[4]));
      if (!paramSet) return false;
      return dynamic_cast<TDoubleParam *>(getLeafParam(fx, paramSet, token)) !=
             nullptr;
    } else
      return false;
  }
  bool isFinished(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    return !previousTokens.empty() && previousTokens.back().getText() == ")";
  }
  bool isComplete(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    int n = (int)previousTokens.size();
    return n >= 2 && (n & 1) == 1 && previousTokens[n - 2].getText() != "(" &&
           getChannel(previousTokens) != nullptr;
  }
  TSyntax::TokenType getTokenType(const std::vector<Token> &previousTokens,
                                  const Token &token) const override {
    return TSyntax::Operator;
  }

  void createNode(Calculator *calc, std::vector<CalculatorNode *> &stack,
                  const std::vector<Token> &tokens) const override {
    int tokenSize = tokens.size();

    std::unique_ptr<CalculatorNode> frameNode(
        (tokenSize > 0 && tokens.back().getText() == ")")
            ? popNode(stack)
            : new VariableNode(calc, CalculatorNode::FRAME));

    if (TDoubleParam *channel = getChannel(tokens))
      stack.push_back(
          new ParamCalculatorNode(calc, channel, std::move(frameNode)));
  }
};

//-------------------------------------------------------------------

class PlasticVertexPattern final : public Pattern {
  TXsheet *m_xsh;

  /*
Full pattern layout:

vertex ( columnNumber , " vertexName " ) . component (  expr )
   0   1      2       3 4      5     6 7 8     9     10  11  12
*/

  enum Positions {
    OBJECT,
    L1,
    COLUMN_NUMBER,
    COMMA,
    QUOTE1,
    VERTEX_NAME,
    QUOTE2,
    R1,
    SELECTOR,
    COMPONENT,
    L2,
    EXPR,
    R2,
    POSITIONS_COUNT
  };

public:
  PlasticVertexPattern(TXsheet *xsh) : m_xsh(xsh) {
    setDescription(
        "vertex(columnNumber, \"vertexName\").action\nVertex data\n"
        "columnNumber must be the number of the column containing the desired "
        "skeleton\n"
        "vertexName must be the name of a Plastic Skeleton vertex\n"
        "action must be one of the parameter names available for a Plastic "
        "Skeleton vertex");
  }

  std::string getFirstKeyword() const override { return "vertex"; }

  bool expressionExpected(
      const std::vector<Token> &previousTokens) const override {
    return (previousTokens.size() == EXPR);
  }

  bool matchToken(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    struct {
      const PlasticVertexPattern *m_this;
      const SkD *skdp(const Token &columnToken) {
        int colIdx = columnToken.getIntValue() -
                     1;  // The first column (1) actually starts at index 0

        if (!m_this->m_xsh->isColumnEmpty(colIdx)) {
          TStageObject *obj =
              m_this->m_xsh->getStageObject(TStageObjectId::ColumnId(colIdx));
          assert(obj);

          if (const SkDP &skdp = obj->getPlasticSkeletonDeformation())
            return skdp.getPointer();
        }

        return 0;
      }
    } locals = {this};

    const std::string &text = token.getText();
    int pos                 = previousTokens.size();

    if (!m_fixedTokens[pos].empty()) return (text == m_fixedTokens[pos]);

    switch (pos) {
    case COLUMN_NUMBER:
      return (token.getType() == Token::Number && locals.skdp(token));

    case VERTEX_NAME:
      if (const SkD *skdp = locals.skdp(previousTokens[COLUMN_NUMBER])) {
        const QString &vertexName = QString::fromStdString(text);
        return (skdp->vertexDeformation(vertexName) != 0);
      }
      break;

    case COMPONENT:
      return std::count(m_components,
                        m_components + sizeof(m_components) / sizeof(Component),
                        text) > 0;
    }

    return false;
  }

  bool isFinished(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    return (previousTokens.size() >= POSITIONS_COUNT);
  }

  bool isComplete(const std::vector<Token> &previousTokens,
                  const Token &token) const override {
    return (previousTokens.size() >= POSITIONS_COUNT ||
            previousTokens.size() == L2);
  }

  TSyntax::TokenType getTokenType(const std::vector<Token> &previousTokens,
                                  const Token &token) const override {
    return TSyntax::Operator;
  }

  void createNode(Calculator *calc, std::vector<CalculatorNode *> &stack,
                  const std::vector<Token> &tokens) const override {
    assert(tokens.size() > COMPONENT);

    std::unique_ptr<CalculatorNode> frameNode(
        (tokens.size() == POSITIONS_COUNT)
            ? popNode(stack)
            : new VariableNode(calc, CalculatorNode::FRAME));

    int colIdx = tokens[COLUMN_NUMBER].getIntValue() - 1;
    if (!m_xsh->isColumnEmpty(colIdx)) {
      TStageObject *obj =
          m_xsh->getStageObject(TStageObjectId::ColumnId(colIdx));
      assert(obj);

      if (const SkDP &skdp = obj->getPlasticSkeletonDeformation()) {
        const QString &vertexName =
            QString::fromStdString(tokens[VERTEX_NAME].getText());
        if (SkVD *skvd = skdp->vertexDeformation(vertexName)) {
          const Component *componentsEnd = m_components + sizeof(m_components) /
                                                              sizeof(Component),
                          *component = std::find(m_components, componentsEnd,
                                                 tokens[COMPONENT].getText());

          if (component != componentsEnd) {
            const TDoubleParamP &param =
                skvd->m_params[component->m_paramId].getPointer();
            stack.push_back(
                new ParamCalculatorNode(calc, param, std::move(frameNode)));
          }
        }
      }
    }
  }

private:
  struct Component {
    std::string m_name;
    SkVD::Params m_paramId;

    bool operator==(const std::string &name) const { return (m_name == name); }
  };

private:
  static const std::string m_fixedTokens[POSITIONS_COUNT];
  static const Component m_components[5];
};

const std::string PlasticVertexPattern::m_fixedTokens[POSITIONS_COUNT] = {
    "vertex", "(", "", ",", "\"", "", "\"", ")", ".", "", "(", "", ")"};

const PlasticVertexPattern::Component PlasticVertexPattern::m_components[] = {
    {"ang", SkVD::ANGLE},
    {"angle", SkVD::ANGLE},
    {"dist", SkVD::DISTANCE},
    {"distance", SkVD::DISTANCE},
    {"so", SkVD::SO}};

}  // namespace

//******************************************************************************
//    API functions
//******************************************************************************

TSyntax::Grammar *createXsheetGrammar(TXsheet *xsh) {
  Grammar *grammar = new Grammar();
  grammar->setFrameRateProvider([xsh]() {
    return xsh && xsh->getScene()
               ? xsh->getScene()->getProperties()->getOutputProperties()->getFrameRate()
               : 24.0;
  });
  grammar->setFilePathDecoder([xsh](const TFilePath& path) {
    return xsh && xsh->getScene() ? xsh->getScene()->decodeFilePath(path)
                                  : path;
  });
  grammar->addPattern(new XsheetReferencePattern(xsh));
  grammar->addPattern(new FxReferencePattern(xsh));
  grammar->addPattern(new PlasticVertexPattern(xsh));
  return grammar;
}

bool dependsOn(TExpression &expr, TDoubleParam *possiblyDependentParam) {
  ParamDependencyFinder pdf(possiblyDependentParam);
  expr.accept(pdf);
  return pdf.found();
}

bool dependsOn(TDoubleParam *param, TDoubleParam *possiblyDependentParam) {
  ParamDependencyFinder pdf(possiblyDependentParam);
  param->accept(pdf);
  return pdf.found();
}

void referenceParams(TExpression &expr, QSet<int> &columnIndices,
                     QSet<TDoubleParam *> &params) {
  ParamReferenceFinder prf;
  expr.accept(prf);
  columnIndices = prf.columnIndices();
  params        = prf.refParams();
}

bool referenceCurveForSnapshot(TExpression &expr, TDoubleParam *&param,
                               bool &hasOffsetLayers) {
  param = nullptr;
  hasOffsetLayers = false;
  static const QRegularExpression literalReference(
      QStringLiteral("^[A-Za-z_][A-Za-z0-9_.]*$"));
  if (!literalReference.match(QString::fromStdString(expr.getText()).trimmed())
           .hasMatch() ||
      !expr.isValid())
    return false;
  ParamReferenceFinder finder;
  expr.accept(finder);
  const QSet<TDoubleParam *> params = finder.refParams();
  if (finder.referenceCount() != 1 || params.size() != 1) return false;
  param = *params.constBegin();
  hasOffsetLayers = finder.hasOffsetLayers();
  return param != nullptr;
}
