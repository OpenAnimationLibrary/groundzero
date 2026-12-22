

#include "texternfx.h"
#include "tsystem.h"
#include "tdoubleparam.h"
#include "timage_io.h"
//#include "tfx.h"
#include "trasterfx.h"
//#include "tsystem.h"
//#include "tparamcontainer.h"
#include "tfxparam.h"
#include "tstream.h"
#include "tmsgcore.h"
#include "tconvert.h"

#include <QString>
#include <QProcess>
#include <QDir>
#include <cmath>
#include <QFileInfo>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/wait.h>
#endif

namespace {

TFilePath getExternFxPath() {
  return TSystem::getBinDir() + "plugins" + "externFxs";
}

std::atomic<bool> externalProgramsAllowed(false);

// A declaration is named by a plain file name inside the declarations folder.
bool isDeclarationName(const std::string& name) {
  if (name.empty() || name[0] == '.' || name.find("..") != std::string::npos)
    return false;
  for (unsigned char character : name)
    if (!std::isalnum(character) && character != '_' && character != '-' &&
        character != '.' && character != ' ')
      return false;
  return true;
}

struct Declaration {
  struct Port {
    std::string name, ext;
    bool isInput;
  };
  TFilePath executable;
  std::string arguments;
  bool direct = false;
  std::vector<Port> ports;
  bool menu = false;
  struct Control {
    std::string name;
    double initial = 0, low = 0, high = 0, step = 1;
    bool bounded = false;
    void apply(TDoubleParamP p) const {
      if (bounded) p->setValueRange(low, high, step);
    }
  };
  std::vector<Control> params;
};

// Reads the declaration installed as <bin>/plugins/externFxs/<name>.xml: the
// only place an external effect's program and arguments come from.
bool parseDeclaration(const std::string& name, Declaration& declaration,
                      std::string& problem) {
  problem = "Check the XML tags, unique names and numeric settings.";
  if (!isDeclarationName(name)) return false;
  try {
    TIStream is(getExternFxPath() + (name + ".xml"));
    if (!is) return false;
    std::string tagName;
    if (!is.matchTag(tagName) || tagName != "externFx") return false;
    declaration.menu = is.getTagAttribute("menu") == "true";
    std::set<std::string> identifiers;
    while (is.matchTag(tagName)) {
      if (tagName == "executable") {
        if (declaration.executable != TFilePath()) {
          problem = "Specify only one executable.";
          return false;
        }
        declaration.executable = TFilePath(is.getTagAttribute("path"));
        declaration.arguments  = is.getTagAttribute("args");
        const auto launch = is.getTagAttribute("launch");
        if (!launch.empty() && launch != "direct") return false;
        declaration.direct = launch == "direct";
        if (declaration.direct && !declaration.executable.isAbsolute()) {
          problem = "Use an absolute path for the executable.";
          return false;
        }
        if (declaration.executable == TFilePath() ||
            declaration.arguments.empty())
          return false;
      } else if (tagName == "inport" || tagName == "outport") {
        const std::string portName = is.getTagAttribute("name");
        const std::string ext      = is.getTagAttribute("ext");
        if (portName.empty() || ext.empty()) return false;
        if (!identifiers.insert(portName).second) return false;
        declaration.ports.push_back({portName, ext, tagName == "inport"});
      } else if (tagName == "param") {
        const std::string paramName = is.getTagAttribute("name");
        if (paramName.empty() || is.getTagAttribute("type") != "double")
          return false;
        if (!identifiers.insert(paramName).second) return false;
        Declaration::Control control;
        control.name = paramName;
        auto number = [&](const char *key, double fallback) {
          const auto text = is.getTagAttribute(key);
          if (text.empty()) return fallback;
          bool ok = false;
          double v = QString::fromStdString(text).toDouble(&ok);
          if (!ok || !std::isfinite(v)) throw TException("invalid FX number");
          return v;
        };
        control.initial = number("default", 0);
        control.bounded = !is.getTagAttribute("min").empty() ||
                          !is.getTagAttribute("max").empty();
        if (declaration.menu &&
            (is.getTagAttribute("min").empty() !=
                 is.getTagAttribute("max").empty() ||
             (!control.bounded && !is.getTagAttribute("step").empty()))) {
          problem = "Provide both min and max when specifying bounds or step.";
          return false;
        }
        if (control.bounded) {
          control.low = number("min", control.initial);
          control.high = number("max", control.initial);
          control.step = number("step", 1);
          if (control.low >= control.high || control.initial < control.low ||
              control.initial > control.high || control.step <= 0) return false;
        }
        declaration.params.push_back(control);
      } else
        return false;
    }
    is.closeChild();
    if (declaration.menu && !declaration.direct) {
      problem = "Menu effects require one executable with launch=direct.";
      return false;
    }
    if (!declaration.direct) return declaration.executable != TFilePath();

    std::set<std::string> used;
    const auto tokens =
        QString::fromStdString(declaration.arguments).simplified().split(' ');
    for (const auto& token : tokens) {
      const int marker = token.indexOf('$');
      if (marker < 0) continue;
      const auto key = token.mid(marker + 1).toStdString();
      if (key.find('$') != std::string::npos || !identifiers.count(key)) {
        problem = "Unknown placeholder $" + key + ". Check the args attribute.";
        return false;
      }
      used.insert(key);
    }
    size_t outputs = 0;
    for (const auto& port : declaration.ports)
      if (!port.isInput) ++outputs;
    if (outputs != 1 || declaration.ports.size() < 2) {
      problem = "Provide at least one input and exactly one output.";
      return false;
    }
    for (const auto& key : identifiers)
      if (!used.count(key)) {
        problem = "Missing $" + key + " in the args attribute.";
        return false;
      }
  } catch (...) {
    return false;
  }
  return true;
}

// Both FX menus scan the same directory. Avoid repeated popups on every scan.
void reportDefinition(const std::string& name, const std::string& problem) {
  const auto message = "External FX " + name + ".xml - " + problem;
  static std::mutex mutex;
  static std::set<std::string> reported;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!reported.insert(message).second) return;
  }
  DVGui::info(QString::fromStdString(message));
}

bool readDeclaration(const std::string& name, Declaration& declaration) {
  std::string problem;
  if (parseDeclaration(name, declaration, problem)) return true;
  if (isDeclarationName(name) &&
      QFileInfo::exists((getExternFxPath() + (name + ".xml")).getQString()))
    reportDefinition(name, problem);
  return false;
}

std::string nodeLabel(const TFx& fx) {
  std::string label     = "\"" + ::to_string(fx.getName()) + "\"";
  const std::wstring id = fx.getFxId();
  return id.empty() ? label : label + " (" + ::to_string(id) + ")";
}

// Reports a program that was not started once per message in this process,
// then fails the frame with the same text.
[[noreturn]] void refuseLaunch(const std::string& message) {
  static std::mutex mutex;
  static std::set<std::string> reported;
  bool first;
  {
    std::lock_guard<std::mutex> lock(mutex);
    first = reported.insert(message).second;
  }
  if (first) DVGui::warning(QString::fromStdString(message));
  throw TException(message);
}

#ifdef _WIN32
DWORD expandExternalArguments(const std::string& arguments,
                              std::vector<char>& command) {
  const DWORD required =
      ExpandEnvironmentStringsA(arguments.c_str(), nullptr, 0);
  if (required == 0) return GetLastError();
  if (required == MAXDWORD) return ERROR_INSUFFICIENT_BUFFER;
  const DWORD capacity = required + 1;
  command.resize(capacity);
  const DWORD written =
      ExpandEnvironmentStringsA(arguments.c_str(), command.data(), capacity);
  if (written == 0) return GetLastError();
  return written > capacity ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS;
}
#endif

std::string runExternalProgram(const std::string& executable,
                               const std::string& arguments) {
#ifdef _WIN32
  const auto failure = [&](const char* operation, DWORD code) {
    return std::string("Cannot ") + operation + " external effect program \"" +
           executable + "\" (Windows error " + std::to_string(code) +
           "). Check the executable path, arguments and environment variables.";
  };
  std::vector<char> command;
  const DWORD expansionError = expandExternalArguments(arguments, command);
  if (expansionError != ERROR_SUCCESS)
    return failure("expand arguments for", expansionError);
  const std::string commandLine = "\"" + executable + "\"" + command.data();
  command.assign(commandLine.begin(), commandLine.end());
  command.push_back('\0');

  STARTUPINFOA startup = {};
  GetStartupInfoA(&startup);
  PROCESS_INFORMATION process = {};
  if (!CreateProcessA(executable.c_str(), command.data(), nullptr, nullptr,
                      TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                      &process))
    return failure("start", GetLastError());

  std::string error;
  DWORD exitCode = 0;
  if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_FAILED)
    error = failure("wait for", GetLastError());
  else if (!GetExitCodeProcess(process.hProcess, &exitCode))
    error = failure("read the exit status of", GetLastError());
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (!error.empty()) return error;
#else
  std::string command = "'";
  for (char character : executable)
    command += character == '\'' ? "'\\''" : std::string(1, character);
  command += "'" + arguments;
  const int status = system(command.c_str());
  if (status == -1)
    return "Cannot start external effect program \"" + executable +
           "\": " + std::strerror(errno) +
           ". Check the executable path and arguments.";
  if (!WIFEXITED(status))
    return "External effect program \"" + executable +
           "\" terminated abnormally. Check the executable and its input "
           "files.";
  const int exitCode = WEXITSTATUS(status);
#endif
  if (exitCode != 0)
    return "External effect program \"" + executable + "\" exited with code " +
           std::to_string(exitCode) + ". Check the arguments and input files.";
  return std::string();
}

// Direct declarations split the installed template before substituting files.
// A path with spaces remains a single argument. No shell or environment expansion.
std::string runDirect(const TFilePath& executable, const std::string& command,
                      const std::map<std::string, TFilePath>& paths,
                      const std::vector<TParamP>& controls, double frame) {
  const QString program = QString::fromStdWString(executable.getWideString());
  const QFileInfo file(program);
  if (!file.isAbsolute() || !file.isFile() || !file.isExecutable())
    return "External FX: missing executable " + ::to_string(executable);
  // Direct templates contain whitespace-separated literal tokens. No shell
  // quotes are needed for either the program or the substituted file paths.
  QStringList args = QString::fromStdString(command).simplified().split(' ');
  for (auto& arg : args) {
    const int marker = arg.indexOf('$');
    if (marker < 0) continue;
    const auto it = paths.find(arg.mid(marker + 1).toStdString());
    if (it != paths.end()) {
      arg = arg.left(marker) + QString::fromStdWString(it->second.getWideString());
      continue;
    }
    const auto name = arg.mid(marker + 1).toStdString();
    TDoubleParamP value;
    for (const auto& control : controls)
      if (control->getName() == name) {
        value = TDoubleParamP(control);
        break;
      }
    if (!value) return "External FX: unknown direct placeholder " + name;
    const double v = value->getValue(frame);
    if (!std::isfinite(v)) return "External FX: invalid control value";
    arg = arg.left(marker) + QString::number(v, 'g', 15);
  }
  QProcess child;
  child.setStandardInputFile(QProcess::nullDevice());
  child.setStandardOutputFile(QProcess::nullDevice());
  child.setStandardErrorFile(QProcess::nullDevice());
  child.start(program, args);
  if (!child.waitForStarted()) return "External FX: " + child.errorString().toStdString();
  if (!child.waitForFinished(60000)) {
    child.kill();
    child.waitForFinished();
    return "External FX: program timed out";
  }
  if (child.exitStatus() != QProcess::NormalExit || child.exitCode() != 0)
    return "External FX: " + ::to_string(executable) + " failed (exit " +
           std::to_string(child.exitCode()) + ")";
  return {};
}

std::string readExternalOutput(const TFilePath& path, const TRaster32P& destination,
                               const std::string& executable) {
  const std::string context = "External effect program \"" + executable + "\" ";
  try {
    TRasterP decoded;
    if (!TImageReader::load(path, decoded))
      return context +
             "did not produce a readable output image. "
             "Check its output port and command arguments.";
    TRaster32P output = decoded;
    if (!output)
      return context +
             "did not produce a 32-bit RGBA output image. "
             "Check its output format.";
    if (output->getSize() != destination->getSize())
      return context +
             "produced an output image with different dimensions. "
             "Keep the output dimensions equal to the input tile.";
    destination->copy(output);
  } catch (...) {
    return "Cannot read the output image from external effect program \"" +
           executable + "\". Check its output format and arguments.";
  }
  return std::string();
}
}  // namespace

//=========================================================

void TExternalProgramPolicy::setAllowed(bool allowed) {
  externalProgramsAllowed = allowed;
}

bool TExternalProgramPolicy::isAllowed() { return externalProgramsAllowed; }

//=========================================================

void TExternFx::getNames(std::vector<std::string> &names) {
  names.clear();
  const QDir dir(QString::fromStdWString(getExternFxPath().getWideString()));
  for (const auto &file : dir.entryInfoList(QStringList() << "*.xml",
                                           QDir::Files | QDir::NoSymLinks)) {
    Declaration declaration;
    const auto id = file.completeBaseName().toStdString();
    if (!isDeclarationName(id)) {
      reportDefinition(id, "Use a simple file name without special characters.");
      continue;
    }
    if (!readDeclaration(id, declaration) || !declaration.menu) continue;
    const QFileInfo program(declaration.executable.getQString());
    if (!program.isFile() || !program.isExecutable()) {
      reportDefinition(id, "Missing or non-executable program. Check the path.");
      continue;
    }
    names.push_back(id);
  }
}

//=========================================================

TExternFx *TExternFx::create(std::string name) {
  TExternalProgramFx *fx = new TExternalProgramFx(name);
  return fx;
}

//=========================================================

TExternalProgramFx::TExternalProgramFx(std::string name)
    : m_externFxName(name) {
  initialize(name);
  setName(L"ExternalProgramFx");
  //    addInputPort("input2", m_input2);
}

//------------------------------------------------------------------

TExternalProgramFx::TExternalProgramFx() : m_externFxName() {
  setName(L"ExternalProgramFx");
  //    addInputPort("input2", m_input2);
}

//------------------------------------------------------------------

TExternalProgramFx::~TExternalProgramFx() {}

//------------------------------------------------------------------

void TExternalProgramFx::initialize(std::string name) {
  Declaration declaration;
  if (!readDeclaration(name, declaration)) return;
  setExecutable(declaration.executable, declaration.arguments);
  m_direct = declaration.direct;
  for (const Declaration::Port& port : declaration.ports)
    addPort(port.name, port.ext, port.isInput);
  for (const auto& control : declaration.params) {
    TDoubleParamP param = new TDoubleParam(control.initial);
    param->setName(control.name);
    control.apply(param);
    m_params.push_back(param);
  }
  // Bound after the last push_back: binding keeps a reference to the element.
  for (TParamP& param : m_params) bindParam(this, param->getName(), param);
}

//------------------------------------------------------------------

void TExternalProgramFx::addPort(std::string portName, std::string ext,
                                 bool isInput) {
  if (isInput) {
    std::unique_ptr<TRasterFxPort> port(new TRasterFxPort());
    TRasterFxPort* input = port.get();
    m_ownedPorts.push_back(std::move(port));
    m_ports[portName] = Port(portName, ext, input);
    addInputPort(portName, *input);
  } else
    m_ports[portName] = Port(portName, ext, 0);
}

//------------------------------------------------------------------

// void TExternalProgramFx::addParam(string paramName, const TParamP &param)
//{
//  m_params[paramName] = param;
//  TFx::addParam(paramName, param);
//}

//------------------------------------------------------------------

TFx *TExternalProgramFx::clone(bool recursive) const {
  // Reopening a definition by scene name could turn a blocked FX into an
  // enabled one. Preserve the loaded schema even when no definition exists.
  auto *fx = new TExternalProgramFx();
  fx->m_externFxName   = m_externFxName;
  fx->m_executablePath = m_executablePath;
  fx->m_args           = m_args;
  fx->m_direct         = m_direct;
  fx->m_loadedCurves   = m_loadedCurves;
  fx->setActiveTimeRegion(getActiveTimeRegion());
  for (int i = 0; i < getInputPortCount(); ++i) {
    const auto name = getInputPortName(i);
    fx->addPort(name, m_ports.at(name).m_ext, true);
  }
  for (const auto &entry : m_ports)
    if (!entry.second.m_port)
      fx->addPort(entry.first, entry.second.m_ext, false);
  for (const auto &source : m_params) {
    TDoubleParamP param = new TDoubleParam();
    param->setName(source->getName());
    fx->m_params.push_back(param);
  }
  // bindParam stores the address of the smart pointer. Bind only after
  // the vector stops growing, never to a temporary local variable.
  for (auto &param : fx->m_params)
    bindParam(fx, param->getName(), param);
  fx->getParams()->copy(getParams());

  // copia ricorsiva sulle porte
  if (recursive) {
    for (int i = 0; i < getInputPortCount(); ++i) {
      TFxPort *port = getInputPort(i);
      if (port->getFx())
        fx->connect(getInputPortName(i), port->getFx()->clone(true));
    }
  }

  // std::map<std::string, TParamP>::const_iterator j;
  // for(j=m_params.begin(); j!=m_params.end(); ++j)
  //  fx->addParam(j->first, j->second->clone());

  return fx;
}

//------------------------------------------------------------------

std::string TExternalProgramFx::getAlias(double frame, const TRenderSettings &info) const {
  return TExternFx::getAlias(frame, info) + "[" + m_externFxName +
         (m_executablePath != TFilePath() && TExternalProgramPolicy::isAllowed() ? ":on]" : ":off]");
}

bool TExternalProgramFx::doGetBBox(double frame, TRectD &bBox,
                                   const TRenderSettings &info) {
  // bBox = TRectD(-30,-30,30,30);
  //  return true;

  std::map<std::string, Port>::const_iterator portIt;
  for (portIt = m_ports.begin(); portIt != m_ports.end(); ++portIt) {
    if (portIt->second.m_port != 0) {
      TRasterFxPort *tmp;
      tmp = portIt->second.m_port;
      if (tmp->isConnected()) {
        TRectD tmpbBox;
        (*tmp)->doGetBBox(frame, tmpbBox, info);
        bBox += tmpbBox;
      }
    }
  }

  if (bBox.isEmpty()) {
    bBox = TRectD();
    return false;
  } else
    return true;
  /*
if(m_input1.isConnected() || m_input2.isConnected())
{
bool ret = m_input1->doGetBBox(frame, bBox) || m_input1->doGetBBox(frame, bBox);
return ret;
}
else
{
bBox = TRectD();
return false;
}
*/
}

//------------------------------------------------------------------

void TExternalProgramFx::doCompute(TTile &tile, double frame,
                                   const TRenderSettings &ri) {
  TRaster32P ras = tile.getRaster();
  if (!ras) return;
  if (m_executablePath == TFilePath())
    refuseLaunch("External effect " + nodeLabel(*this) +
                 " did not run: no program is installed for it on this "
                 "computer. Install its declaration \"" +
                 m_externFxName +
                 ".xml\" in the plugins/externFxs folder next to the "
                 "application.");
  // Every preview, render and batch frame reaches the program through here,
  // before any input is computed or written.
  if (!TExternalProgramPolicy::isAllowed())
    refuseLaunch("External effect " + nodeLabel(*this) + " did not run \"" +
                 ::to_string(m_executablePath) +
                 "\": external effect programs are turned off. Turn on "
                 "Preferences > Preview/Render > Run External Effect "
                 "Programs, or pass -allowexternalprograms to tcomposer.");
  std::string args           = m_args;
  std::string executablePath = ::to_string(m_executablePath);
  std::map<std::string, TFilePath> tmpFiles;  // portname --> file
  TFilePath outputTmpFile;

  std::map<std::string, Port>::const_iterator portIt;
  for (portIt = m_ports.begin(); portIt != m_ports.end(); ++portIt) {
    TFilePath fp            = TSystem::getUniqueFile("externfx");
    fp                      = fp.withType(portIt->second.m_ext);
    tmpFiles[portIt->first] = fp;
    if (portIt->second.m_port == 0)  // solo una porta e' di output
      outputTmpFile = fp;
    else {
      TRasterFxPort *tmp;
      tmp = portIt->second.m_port;
      if (tmp->isConnected()) {
        (*tmp)->compute(tile, frame, ri);
        TImageWriter::save(fp, ras);
      }
    }
  }

  std::string processError;
  if (m_direct) {
    processError = runDirect(m_executablePath, m_args, tmpFiles, m_params, frame);
  } else {
    // args e' della forma "$src $ctrl -o $out -v $value"
    // sostituisco le variabili
    int i = 0;
    for (;;) {
      i = args.find('$', i);
      if (i == (int)std::string::npos) break;
      int j   = i + 1;
      int len = args.length();
      while (j < len && isalnum(args[j])) j++;
      // un '$' non seguito da caratteri alfanumerici va ignorato
      if (j == i + 1) {
        // la sequenza '$$' diventa '$'
        if (j < len && args[j] == '$') args.replace(i, 2, "$");
        i++;
        continue;
      }
      // ho trovato una variabile
      int m            = j - i - 1;
      std::string name = args.substr(i + 1, m);
      // calcolo il valore.
      std::string value;

      std::map<std::string, TFilePath>::const_iterator it;
      it = tmpFiles.find(name);
      if (it != tmpFiles.end()) {
        // e' una porta. il valore e' il nome del
        // file temporaneo
        value = "\"" + ::to_string(it->second.getWideString()) + "\"";
      } else {
        // e' un parametro
        // se il nome non viene riconosciuto sostituisco la stringa nulla
        TDoubleParamP param = TParamP(getParams()->getParam(name));
        if (param) value    = std::to_string(param->getValue(frame));
      }

      args.replace(i, m + 1, value);
    }
    args                     = " " + args;
    processError = runExternalProgram(executablePath, args);
  }

  if (processError.empty())
    processError = readExternalOutput(outputTmpFile, ras, executablePath);

  // butto i file temporanei creati
  std::map<std::string, TFilePath>::const_iterator fileIt;
  for (fileIt = tmpFiles.begin(); fileIt != tmpFiles.end(); ++fileIt) {
    if (TFileStatus(fileIt->second).doesExist() == true) try {
        TSystem::deleteFile(fileIt->second);
      } catch (...) {
      }
  }
  if (TFileStatus(outputTmpFile).doesExist() == true) try {
      TSystem::deleteFile(outputTmpFile);
    } catch (...) {
    }
  if (!processError.empty()) {
    if (m_direct) reportDefinition(m_externFxName, processError);
    throw TException(processError);
  }
}

//------------------------------------------------------------------

void TExternalProgramFx::loadData(TIStream &is) {
  std::string tagName;
  while (is.openChild(tagName)) {
    if (tagName == "path") {
      // A scene never chooses the program: the installed declaration does.
      TFilePath ignoredPath;
      is >> ignoredPath;
    } else if (tagName == "args") {
      std::string ignoredArguments;
      is >> ignoredArguments;
    } else if (tagName == "name") {
      is >> m_externFxName;
      // initialize(m_externFxName);
    } else if (tagName == "params") {
      while (is.matchTag(tagName)) {
        if (tagName == "param") {
          // assert(0);
          std::string paramName = is.getTagAttribute("name");
          TDoubleParamP param   = new TDoubleParam();
          param->setName(paramName);
          m_params.push_back(param);
        } else
          throw TException("unexpected tag " + tagName);
      }
      for (int i = 0; i < (int)m_params.size(); i++)
        bindParam(this, m_params[i]->getName(), m_params[i]);
    } else if (tagName == "curves") {
      size_t index = 0;
      while (is.openChild(tagName)) {
        if (tagName != "curve" || index >= m_params.size())
          throw TException("invalid External FX curve");
        m_params[index++]->loadData(is);
        is.closeChild();
      }
      if (index != m_params.size())
        throw TException("incomplete External FX curves");
      m_loadedCurves = true;
    } else if (tagName == "ports") {
      while (is.matchTag(tagName)) {
        if (tagName == "port") {
          std::string name = is.getTagAttribute("name");
          std::string ext  = is.getTagAttribute("ext");
          addPort(name, ext, true);
        } else if (tagName == "outport") {
          std::string name = is.getTagAttribute("name");
          std::string ext  = is.getTagAttribute("ext");
          addPort(name, ext, false);
        } else
          throw TException("unexpected tag " + tagName);
      }
    } else if (tagName == "super") {
      TExternFx::loadData(is);
    } else
      throw TException("unexpected tag " + tagName);
    is.closeChild();
  }
  Declaration declaration;
  setExecutable(TFilePath(), std::string());
  if (!readDeclaration(m_externFxName, declaration)) return;
  if (declaration.direct) {
    if (m_ports.size() != declaration.ports.size() ||
        m_params.size() != declaration.params.size()) return;
    for (const auto& port : declaration.ports) {
      auto it = m_ports.find(port.name);
      if (it == m_ports.end() || it->second.m_ext != port.ext ||
          bool(it->second.m_port) != port.isInput) return;
    }
    for (size_t i = 0; i < m_params.size(); ++i)
      if (m_params[i]->getName() != declaration.params[i].name) return;
    for (size_t i = 0; i < m_params.size(); ++i)
      declaration.params[i].apply(TDoubleParamP(m_params[i]));
  }
  setExecutable(declaration.executable, declaration.arguments);
  m_direct = declaration.direct;
}

void TExternalProgramFx::saveData(TOStream &os) {
  os.child("name") << m_externFxName;
  os.child("path") << m_executablePath;
  os.child("args") << m_args;
  os.openChild("params");
  for (int i = 0; i < getParams()->getParamCount(); i++) {
    std::map<std::string, std::string> attr;
    attr["name"] = getParams()->getParamName(i);
    attr["type"] = "double";
    os.openCloseChild("param", attr);
  }
  os.closeChild();
  if ((m_direct || m_loadedCurves) && !m_params.empty()) {
    os.openChild("curves");
    for (auto &param : m_params) {
      os.openChild("curve");
      param->saveData(os);
      os.closeChild();
    }
    os.closeChild();
  }
  os.openChild("ports");
  std::map<std::string, Port>::iterator portIt;
  for (portIt = m_ports.begin(); portIt != m_ports.end(); ++portIt) {
    std::map<std::string, std::string> attr;
    attr["name"]        = portIt->second.m_name;
    attr["ext"]         = portIt->second.m_ext;
    std::string tagName = portIt->second.m_port == 0 ? "outport" : "port";
    os.openCloseChild(tagName, attr);
  }
  os.closeChild();
  os.openChild("super");
  TExternFx::saveData(os);
  os.closeChild();
}

//------------------------------------------------------------------

#ifdef CICCIO
//-------------------------------------------------------------------

void ExternalProgramFx::doCompute(TTile &tile, double frame,
                                  const TRenderSettings &ri) {
  if (!m_input1.isConnected() || !m_input2.isConnected()) {
    tile.getRaster()->clear();
    return;
  }
  std::string name1("C:\\temp\\uno..tif");
  std::string name2("C:\\temp\\due..tif");
  std::string outname("C:\\temp\\outfile.0001.jpg");
  std::string program("C:\\temp\\xdissolve.exe");
  std::string extension(".jpg");
  TFilePath programpath(program);

  m_input1->compute(tile, frame, ri);
  TFilePath fname1(name1);
  TFilePath fname2(name2);
  std::string tmp1 = fname1.getName() + extension;
  std::string tmp2 = fname2.getName() + extension;

  TFilePath tmpname1(fname1.getParentDir() + tmp1);
  TFilePath tmpname2(fname2.getParentDir() + tmp2);
  TFilePath out(outname);
  TImageWriter::save(tmpname1, tile.getRaster());
  m_input2->compute(tile, frame, ri);
  TImageWriter::save(tmpname2, tile.getRaster());

  std::string arglist = " -range1 1 1 -start2 1 -startout 1 ";
  arglist += toString(tmpname1.getWideString());
  arglist += " " + toString(tmpname2.getWideString());
  arglist += " " + outname;
  std::string cmdline = program + arglist;

#ifdef _WIN32
  STARTUPINFO si;
  PROCESS_INFORMATION pinfo;

  GetStartupInfo(&si);

  BOOL ret =
      CreateProcess(NULL,                     // name of executable module
                    (char *)cmdline.c_str(),  // command line string
                    NULL,                     // SD
                    NULL,                     // SD
                    TRUE,                     // handle inheritance option
                    CREATE_NO_WINDOW, /*CREATE_NEW_CONSOLE*/  // creation flags
                    NULL,   // new environment block
                    NULL,   // current directory name
                    &si,    // startup information
                    &pinfo  // process information
                    );

  if (!ret) DWORD err = GetLastError();

  // aspetta che il processo termini
  WaitForSingleObject(pinfo.hProcess, INFINITE);

  DWORD exitCode;
  ret = GetExitCodeProcess(pinfo.hProcess,  // handle to the process
                           &exitCode);      // termination status

#else
  int exitCode = system(cmdline.c_str());
#endif
  TImageReader::load(out, tile.getRaster());

  TSystem::deleteFile(tmpname1);
  TSystem::deleteFile(tmpname2);
  TSystem::deleteFile(out);
}

FX_PLUGIN_IDENTIFIER(ExternalProgramFx, "externalProgramFx");
* /

#endif
    FX_IDENTIFIER(TExternalProgramFx, "externalProgramFx")
