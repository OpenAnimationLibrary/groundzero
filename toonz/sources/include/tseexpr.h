#pragma once

#ifndef TSEEXPR_INCLUDED
#define TSEEXPR_INCLUDED

#include "tcommon.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#undef DVAPI
#ifdef TNZBASE_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

// Native ownership and value types. No SeExpr ABI objects escape this API.
namespace TSeExpr {

// Render hosts can detect GUI-safe expression failures at a batch boundary.
// The counter carries no source text or document data.
DVAPI std::uint64_t failureCount();
DVAPI void reportFailure();

enum class Type { Scalar, Vector, String };
enum class Lifetime { Constant, Uniform, Varying };
enum class Backend { Interpreter, LLVM };

// Why a compile or an evaluation failed. The kind is tagged where the failure
// is raised, so a host names a cause without reading message text.
enum class ErrorKind {
  None,
  Compile,            // the source does not compile
  InstructionBudget,  // one evaluation ran past Options::maxInstructions
  FrameBudget,        // a FrameBudget the host installed ran out
  Nonfinite,          // the result has a NaN or infinite component
  SampleRadius,       // a host function was asked beyond its declared extent
  Cancelled,          // Options::cancelled said stop
  UnsupportedDocument,  // a host's saved document is of a version it cannot run
  Other
};

// The stable name of a kind: none, compile, budget, frame_budget, nonfinite,
// sample_radius, cancelled, unsupported_document or other.
DVAPI const char *errorKindName(ErrorKind kind);
// The kind a name stands for; ErrorKind::None for a name no kind has.
DVAPI ErrorKind parseErrorKind(const std::string &name);

// What a host function throws, and what the evaluator throws for a budget or
// a cancel, to say why an evaluation failed. Program::errorKind() reports it.
class Failure : public std::runtime_error {
public:
  Failure(ErrorKind kind, const std::string &message)
      : std::runtime_error(message), m_kind(kind) {}
  ErrorKind kind() const noexcept { return m_kind; }

private:
  ErrorKind m_kind;
};

// A step budget for one program over a whole frame. While a Scope of it lives
// on a thread, every evaluation that thread makes counts its steps against it
// as well as against its own limit (Options::maxInstructions), and fails with
// ErrorKind::FrameBudget when the frame's steps run out; outside a Scope the
// budget counts nothing. A host that runs several programs for every pixel
// makes one budget for each before the pixel loop and opens the Scope of a
// program around its evaluations, so each program has a limit of its own and
// one that spends more than its share fails at that limit. Scopes nest and end
// in reverse order of creation.
class DVAPI FrameBudget {
public:
  FrameBudget(std::size_t instructions, std::function<bool()> cancelled);
  ~FrameBudget();
  FrameBudget(const FrameBudget &) = delete;
  FrameBudget &operator=(const FrameBudget &) = delete;

  class DVAPI Scope {
  public:
    explicit Scope(FrameBudget &budget);
    ~Scope();
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

  private:
    FrameBudget &m_budget;
  };

private:
  class Imp;
  std::unique_ptr<Imp> m_imp;
};

struct DVAPI Value {
  Type type = Type::Scalar;
  std::vector<double> number{0.0};
  std::string text;

  static Value scalar(double value);
  static Value vector(double x, double y, double z);
  static Value numeric(std::vector<double> values);
  static Value string(std::string value);
  bool isFinite() const;
};

struct Error {
  std::string message;
  int begin = 0;  // UTF-8 source byte offsets, end exclusive.
  int end = 0;
};

struct Variable {
  std::string name;  // Without the optional source '$' prefix.
  Value value;
  Lifetime lifetime = Lifetime::Varying;
};

struct Function {
  std::string name;
  std::string documentation;
  Type resultType = Type::Scalar;
  std::vector<Type> argumentTypes;
  // -1 means exactly argumentTypes.size(). A variadic signature repeats its
  // last argument type; an empty signature with maxArgs > 0 accepts scalars.
  int minArgs = -1;
  int maxArgs = -1;
  std::function<Value(const std::vector<Value> &)> evaluate;
  int resultDimension = 3;
  std::vector<int> argumentDimensions;  // Vector arguments default to 3.
};

struct FunctionInfo {
  std::string name;
  std::string documentation;
  int minArgs = 0;
  int maxArgs = 0;
  bool threadSafe = true;
};

struct Options {
  Backend backend = Backend::Interpreter;
  Type resultType = Type::Vector;
  int resultDimension = 3;  // Used for Type::Vector; scalar/string have dimension 1.
  std::size_t maxSourceBytes = 65536;
  std::size_t maxNesting = 128;
  std::size_t maxVariables = 512;
  // The upstream interpreter supplies operations for dimensions 1 through 16.
  std::size_t maxDimension = 16;
  std::size_t maxInstructions = 1000000;
  std::size_t maxStringBytes = 1048576;
  // Rendering hosts reject console-output functions explicitly. General
  // authoring/evaluation tools may opt in; this does not change the grammar.
  bool allowConsoleOutput = false;
  bool requireFiniteResult = true;
  std::function<bool()> cancelled;
  // Optional host exception formatter (for native exceptions that do not
  // derive from std::exception). It must not throw.
  std::function<std::string(std::exception_ptr)> exceptionMessage;
};

// Each Program owns a complete interpreter and its custom functions. Use a
// separate Program per render worker; concurrent calls on one Program are not
// supported. Reentrant calls or mutation from a compile/evaluation callback
// are rejected; distinct Programs may be nested. Moving an active Program
// throws before transferring ownership. Returned Values own their storage.
class DVAPI Program {
public:
  Program();
  ~Program();
  Program(Program &&);
  Program &operator=(Program &&);
  Program(const Program &) = delete;
  Program &operator=(const Program &) = delete;

  bool compile(const std::string &source,
               const std::vector<Variable> &variables = {},
               const std::vector<Function> &functions = {},
               const Options &options = Options());
  bool isValid() const;
  bool setVariable(const std::string &name, const Value &value);
  bool setScalar(const std::string &name, double value);
  bool setVector(const std::string &name, double x, double y, double z);
  bool setString(const std::string &name, const std::string &value);
  bool evaluate(Value &result);
  // Sequentially evaluates rows with the same compiled expression. Results
  // are cleared on any error; successful rows retain their last input values.
  bool evaluateBatch(const std::vector<std::vector<Variable>> &rows,
                     std::vector<Value> &results);

  const std::string &source() const;
  Type resultType() const;
  const std::vector<Error> &errors() const;
  std::string errorMessage() const;
  // Why the last compile or evaluation failed; None while there is no error.
  ErrorKind errorKind() const;
  std::vector<std::string> usedVariables() const;
  std::vector<std::string> usedFunctions() const;

  static std::vector<FunctionInfo> builtinFunctions();
  // Native host extensions are separate from the audited upstream registry.
  static std::vector<FunctionInfo> nativeFunctions();
  static bool backendAvailable(Backend backend);
  static std::string engineVersion();
  static unsigned int functionPolicyVersion();

private:
  class Imp;
  std::unique_ptr<Imp> m_imp;
};

}  // namespace TSeExpr

#endif
