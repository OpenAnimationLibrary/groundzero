// A root folder named on the command line (-TOONZROOT) is registered like the
// other command line paths, so the code that must leave an explicit root alone
// can find it (W8-7).

#include "tenv.h"
#include "tfilepath.h"

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char *message) {
  if (condition) return;
  std::cerr << "FAILED: " << message << std::endl;
  std::exit(1);
}

}  // namespace

int main() {
  const std::string rootName    = TEnv::getRootVarName();
  const std::string libraryName = TEnv::getSystemVarPrefix() + "LIBRARY";

  require(TEnv::setArgPathValue(rootName, "/custom/root"),
          "the root argument is accepted");
  require(TEnv::getSystemVarPathValue(rootName) == TFilePath("/custom/root"),
          "the root argument is stored under the root variable name");
  require(TEnv::getStuffDir() == TFilePath("/custom/root"),
          "the stuff folder is the root argument");
  require(TEnv::getSystemVarPathValue(libraryName) ==
              TFilePath("/custom/root/library"),
          "a path the root derives is registered");

  require(TEnv::setArgPathValue(libraryName, "/custom/library"),
          "an explicit path argument is accepted");
  require(TEnv::getSystemVarPathValue(libraryName) ==
              TFilePath("/custom/library"),
          "an explicit path argument replaces the derived one");
  require(!TEnv::setArgPathValue("NOT_A_PATH_VARIABLE", "/x"),
          "an unknown variable is refused");
  return 0;
}
