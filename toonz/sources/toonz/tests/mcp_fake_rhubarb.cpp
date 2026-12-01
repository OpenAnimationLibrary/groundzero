// A stand-in for Rhubarb Lip Sync, built for tests only (contract w7-audio
// §5): it accepts exactly the argument lists the worker builds, refuses any
// environment other than R-PROG-8's, and answers each failure mode a test
// selects with the first line of the dialog file, "fake:MODE".
//
// Modes: ok (the default), exit, crash, hang, memory, big_output, big_stdout,
// big_stderr, malformed, slow. `--version` prints the version in
// res/fake-version beside the program, or 1.13.0.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
extern char** environ;
#endif

namespace {

namespace fs = std::filesystem;

[[noreturn]] void fail(int code, const std::string& message) {
  std::cerr << "fake-rhubarb: " << message << '\n';
  std::exit(code);
}

std::string readFile(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}

// The folder the program was started from, found as the real Rhubarb finds
// its res/ (whereami). On Windows that is the loader's path of the module:
// fs::canonical asks for the file's final path name, which a program in the
// worker's AppContainer cannot get (it reads only its own tool folder, not
// the folders above it or the volume's mount manager).
fs::path programDirectory(const char* argv0) {
#ifdef _WIN32
  (void)argv0;
  std::wstring buffer(32768, L'\0');
  const DWORD length =
      GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
  if (length == 0 || length >= buffer.size())
    fail(5, "cannot resolve the program directory");
  buffer.resize(length);
  return fs::path(buffer).parent_path();
#else
  std::error_code error;
  const fs::path program = fs::canonical(argv0, error);
  if (error) fail(5, "cannot resolve the program directory");
  return program.parent_path();
#endif
}

// R-PROG-8: exactly PATH and LC_ALL, and for a run in a job directory HOME
// and TMPDIR naming it, the working directory.
void requireFixedEnvironment(bool job) {
#ifndef _WIN32
  std::set<std::string> names;
  for (char** entry = environ; *entry; ++entry) {
    const std::string text(*entry);
    names.insert(text.substr(0, text.find('=')));
  }
  std::set<std::string> expected{"PATH", "LC_ALL"};
  if (job) expected.insert({"HOME", "TMPDIR"});
  if (names != expected) fail(4, "unexpected environment");
  if (isatty(0)) fail(4, "standard input is not the null device");
  if (!job) return;
  const char* home = std::getenv("HOME");
  const char* temp = std::getenv("TMPDIR");
  std::error_code error;
  const fs::path current = fs::current_path(error);
  if (std::string(std::getenv("PATH")) != "/usr/bin:/bin" ||
      std::string(std::getenv("LC_ALL")) != "C" || !home || !temp ||
      fs::path(home) != current || fs::path(temp) != current)
    fail(4, "unexpected environment values or working directory");
#else
  (void)job;
#endif
}

int printVersion(const fs::path& directory) {
  std::string version = readFile(directory / "res" / "fake-version");
  while (!version.empty() && (version.back() == '\n' || version.back() == '\r'))
    version.pop_back();
  if (version.empty()) version = "1.13.0";
  std::cout << "Rhubarb Lip Sync version " << version << '\n';
  return 0;
}

struct Request final {
  std::string recognizer;
  std::string extended;
  std::string dialog;
  std::string output;
  std::string input;
};

// The worker's argument list, in its order (contract w7-audio §5 step 2).
Request parseArguments(const std::vector<std::string>& args) {
  Request request;
  size_t index = 0;
  const auto take = [&](const std::string& flag) {
    if (index + 1 >= args.size() || args[index] != flag)
      fail(2, "unexpected argument list at " + flag);
    index += 2;
    return args[index - 1];
  };
  if (args.empty() || args[0] != "--machineReadable")
    fail(2, "unexpected argument list");
  index = 1;
  if (take("--exportFormat") != "json") fail(2, "export format is not json");
  request.recognizer = take("--recognizer");
  request.extended   = take("--extendedShapes");
  if (index < args.size() && args[index] == "--dialogFile")
    request.dialog = take("--dialogFile");
  const std::string threads = take("--threads");
  if (threads.empty() || threads.find_first_not_of("0123456789") !=
                             std::string::npos)
    fail(2, "threads is not a number");
  request.output = take("--output");
  if (index + 1 != args.size()) fail(2, "unexpected argument list end");
  request.input = args[index];
  if (request.recognizer != "pocketsphinx" && request.recognizer != "phonetic")
    fail(2, "unknown recognizer");
  if (!request.extended.empty() && request.extended != "GHX")
    fail(2, "unknown extended shapes");
  if (request.output != "output.json" || request.input != "input.wav" ||
      (!request.dialog.empty() && request.dialog != "dialog.txt"))
    fail(2, "files outside the job directory");
  return request;
}

std::string mode(const Request& request) {
  if (request.dialog.empty()) return "ok";
  const std::string text = readFile(request.dialog);
  const std::string line = text.substr(0, text.find('\n'));
  return line.rfind("fake:", 0) == 0 ? line.substr(5) : "ok";
}

unsigned littleEndian(const std::string& bytes, size_t offset, int size) {
  unsigned value = 0;
  for (int index = size - 1; index >= 0; --index)
    value = value * 256 + static_cast<unsigned char>(bytes[offset + index]);
  return value;
}

// Seconds of a PCM WAV: the fmt and data chunks are found by walking the
// RIFF chunks, as a real reader does.
double wavSeconds(const std::string& path) {
  const std::string bytes = readFile(path);
  if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") != 0 ||
      bytes.compare(8, 4, "WAVE") != 0)
    fail(6, "input.wav is not a WAV file");
  unsigned rate = 0, block = 0, length = 0;
  size_t offset = 12;
  while (offset + 8 <= bytes.size()) {
    const unsigned size = littleEndian(bytes, offset + 4, 4);
    if (bytes.compare(offset, 4, "fmt ") == 0 && offset + 8 + 16 <= bytes.size()) {
      rate  = littleEndian(bytes, offset + 12, 4);
      block = littleEndian(bytes, offset + 20, 2);
    } else if (bytes.compare(offset, 4, "data") == 0) {
      length = size;
      break;
    }
    offset += 8 + size + (size & 1);
  }
  if (rate == 0 || block == 0 || length == 0) fail(6, "input.wav has no samples");
  return double(length / block) / rate;
}

// Contiguous cues every 0.08 s, cycling through the shape set, ending at the
// audio's duration rounded down to the centisecond.
std::string analysis(const Request& request) {
  const double duration  = wavSeconds(request.input);
  const std::string set  = request.extended.empty() ? "ABCDEF" : "ABCDEFGHX";
  const long centiseconds = long(duration * 100);
  if (centiseconds < 1) fail(6, "input.wav is too short");
  std::ostringstream json;
  json << "{\n  \"metadata\": {\n    \"soundFile\": \"input.wav\",\n"
       << "    \"duration\": " << centiseconds / 100 << '.'
       << (centiseconds % 100 < 10 ? "0" : "") << centiseconds % 100
       << "\n  },\n  \"mouthCues\": [";
  long start = 0;
  for (int cue = 0; start < centiseconds; ++cue) {
    const long end = std::min(centiseconds, start + 8);
    json << (cue ? ",\n" : "\n") << "    { \"start\": " << start / 100 << '.'
         << (start % 100 < 10 ? "0" : "") << start % 100
         << ", \"end\": " << end / 100 << '.' << (end % 100 < 10 ? "0" : "")
         << end % 100 << ", \"value\": \"" << set[cue % set.size()] << "\" }";
    start = end;
  }
  json << "\n  ]\n}\n";
  return json.str();
}

void writeOutput(const std::string& text) {
  std::ofstream file("output.json", std::ios::binary);
  file << text;
}

void progress() {
  std::cerr << "{ \"type\": \"start\", \"file\": \"input.wav\", "
               "\"log\": { \"level\": \"Info\", \"message\": \"Application "
               "startup.\" } }\n"
            << "{ \"type\": \"progress\", \"value\": 1.00 }\n"
            << "{ \"type\": \"success\", \"file\": \"input.wav\" }\n";
}

void wasteMemory() {
  std::vector<char*> blocks;
  for (int index = 0; index < 64; ++index) {
    char* block = static_cast<char*>(std::malloc(64u << 20));
    if (!block) break;
    std::memset(block, 1, 64u << 20);
    blocks.push_back(block);
  }
  std::this_thread::sleep_for(std::chrono::seconds(120));
}

int analyse(const Request& request) {
  const std::string selected = mode(request);
  if (selected == "exit") fail(3, "recognition failed");
  if (selected == "crash") std::abort();
  if (selected == "hang") std::this_thread::sleep_for(std::chrono::hours(1));
  if (selected == "memory") wasteMemory();
  if (selected == "slow") std::this_thread::sleep_for(std::chrono::seconds(6));
  if (selected == "big_stdout") {
    std::cout << std::string(2 << 20, 'x');
    std::cout.flush();
    std::this_thread::sleep_for(std::chrono::seconds(60));
  }
  if (selected == "big_stderr") {
    std::cerr << std::string(2 << 20, 'x');
    std::this_thread::sleep_for(std::chrono::seconds(60));
  }
  if (selected == "big_output") {
    writeOutput(std::string(2 << 20, ' '));
    std::this_thread::sleep_for(std::chrono::seconds(60));
  }
  if (selected == "malformed") {
    writeOutput("{\"metadata\": {}, \"mouthCues\": [ {\"start\": 0");
    return 0;
  }
  progress();
  writeOutput(analysis(request));
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const fs::path directory = programDirectory(argv[0]);
  std::vector<std::string> args(argv + 1, argv + argc);
  const bool version = args.size() == 1 && args[0] == "--version";
  requireFixedEnvironment(!version);
  std::error_code error;
  if (!fs::is_directory(directory / "res", error))
    fail(5, "res/ is missing beside the program");
  if (version) return printVersion(directory);
  return analyse(parseArguments(args));
}
