// SPDX-License-Identifier: BSD-3-Clause

// On macOS the window system asks, once a process has ended abnormally,
// whether to reopen its windows, and a batch render has no window to answer
// with: tcomposer hung on the dialog. tcomposer now registers, before it
// creates its application, that no window state is restored
// (ignoreWindowStateRestoration). This test calls that function and reads the
// registration domain back, which no other setting of the machine changes.

#include "../batch_process.h"

#import <Foundation/Foundation.h>

#include <iostream>

namespace {

bool registeredAs(NSDictionary *registered, NSString *key, BOOL expected) {
  id value = [registered objectForKey:key];
  if (![value isKindOfClass:[NSNumber class]]) {
    std::cerr << "FAIL: " << [key UTF8String] << " is not registered\n";
    return false;
  }
  if ([value boolValue] != expected) {
    std::cerr << "FAIL: " << [key UTF8String] << " is registered as "
              << (expected ? "NO" : "YES") << "\n";
    return false;
  }
  return true;
}

}  // namespace

int main() {
  ignoreWindowStateRestoration();
  @autoreleasepool {
    NSDictionary *registered = [[NSUserDefaults standardUserDefaults]
        volatileDomainForName:NSRegistrationDomain];
    if (!registeredAs(registered, @"ApplePersistenceIgnoreState", YES) ||
        !registeredAs(registered, @"NSQuitAlwaysKeepsWindows", NO))
      return 1;
  }
  std::cout << "tcomposer_windowstate: PASS\n";
  return 0;
}
