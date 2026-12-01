#include "automation_activity.h"

#include <QCoreApplication>

#ifdef __APPLE__
#include <AppKit/AppKit.h>
#endif

namespace GroundzeroAutomation {

void prepareHeadlessProcess() {
#ifdef __APPLE__
  // Keep Qt's cocoa plugin from turning the process into a foreground
  // application, which it does for any bundle without LSUIElement; the editor
  // needs the bundle as it is. Children (scene hosts, helpers) inherit this.
  qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1");
  QCoreApplication::setAttribute(Qt::AA_PluginApplication);
  // Making NSApplication checks the process in with LaunchServices as the
  // kind of application the main bundle's information names. The bundle has
  // no LSUIElement (the editor is a regular application), so the process was
  // checked in as a regular application and made prohibited only afterwards:
  // other processes could see it as regular for that moment (issue #200).
  // Naming it a UI element in this process's copy of the information first
  // checks it in as one. A copy that cannot be changed leaves it as before,
  // and the policy below still applies.
  @try {
    id info = [[NSBundle mainBundle] infoDictionary];
    if ([info isKindOfClass:[NSMutableDictionary class]]) {
      NSMutableDictionary* writable = info;
      [writable setObject:@YES forKey:@"LSUIElement"];
    }
  } @catch (NSException* refused) {
    (void)refused;
  }
  [[NSApplication sharedApplication]
      setActivationPolicy:NSApplicationActivationPolicyProhibited];
  // The registration domain lasts for this process only and changes nothing
  // the application stores.
  [[NSUserDefaults standardUserDefaults] registerDefaults:@{
    @"ApplePersistenceIgnoreState" : @YES,
    @"NSQuitAlwaysKeepsWindows" : @NO
  }];
  // Held, never ended: the process exits with the activity in place.
  static id activity = [[[NSProcessInfo processInfo]
      beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                        reason:@"Automation process answering its protocol"]
      retain];
  (void)activity;
#endif
}

void completeFirstEventPass() {
  QCoreApplication::sendPostedEvents();
#ifdef __APPLE__
  // The first message to the class runs its +initialize, which the first
  // window update of the event loop would otherwise run.
  [NSTextInputContext class];
#endif
}

}  // namespace GroundzeroAutomation
