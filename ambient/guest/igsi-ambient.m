// SPDX-License-Identifier: GPL-3.0-or-later
//
// igsi-ambient [standby] [always-on]: runs in iOS, as a launch daemon (../prepare.sh).
//
// standby: tells SpringBoard when the phone is mounted for StandBy. An iPhone's motion
// coprocessor works that out (CMMagicMountManager), and iDroid has none. Here it is: on external
// power, on its side, tilted, and still for two seconds. SpringBoard is told through its test
// automation service, whose "presented" is what its trigger says for a mounted phone. Whether
// StandBy may show then (locked, turned on in Settings, no CarPlay) stays SpringBoard's.
//
// always-on: keeps kAlwaysOn there while iOS shows its Always-On display, for igsi-display to
// put the panel in its low-power mode.
//
// And always: keeps kOrientation saying how iOS's interface is turned, for igsi-display to show
// it upright on an external screen, as an iPhone does.
//
// Written against iOS 27.2's frameworks; all of them are looked up when it runs, and one that
// is missing only leaves its half out.
#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <notify.h>
#include <sys/stat.h>
#include <unistd.h>

static const char kDir[] = "/private/var/idroid";
static const char kHomeReady[] = "/private/var/idroid/home-ready";  // iDroid's installd
static const char kAlwaysOn[] = "/private/var/idroid/always-on";
static const char kOrientation[] = "/private/var/idroid/orientation";

@interface SBSTestAutomationService : NSObject
- (void)setAmbientPresentationState:(long long)state;  // 0 dismissed, 1 presented
@end

@interface FBSOrientationUpdate : NSObject
@property(readonly) long long orientation;  // UIInterfaceOrientation
@end

@interface FBSOrientationObserver : NSObject
- (long long)activeInterfaceOrientation;
- (void)setHandler:(void (^)(FBSOrientationUpdate *))handler;
@end

@interface BLSBacklight : NSObject
+ (instancetype)sharedBacklight;
@property(readonly) long long backlightState;  // 0 off, 1 always-on, 2 on, 3 dimmed
- (void)addObserver:(id)observer;
@end

static void *framework(const char *name) {
  char path[256];
  snprintf(path, sizeof path, "/System/Library/PrivateFrameworks/%s.framework/%s", name, name);
  return dlopen(path, RTLD_LAZY);
}

// ---- StandBy ----

static CFTypeRef (*copyPowerInfo)(void);           // IOPSCopyPowerSourcesInfo
static CFStringRef (*providingPower)(CFTypeRef);   // IOPSGetProvidingPowerSourceType

static BOOL externalPower(void) {
  CFTypeRef info = copyPowerInfo();
  if (!info) return NO;
  CFStringRef type = providingPower(info);
  const BOOL on = type && CFEqual(type, CFSTR("AC Power"));
  CFRelease(info);
  return on;
}

@interface StandBy : NSObject
@end
@implementation StandBy {
  SBSTestAutomationService *_springBoard;
  CMMotionManager *_motion;
  NSOperationQueue *_queue;
  int _lockToken, _powerToken;
  BOOL _locked, _mounted, _told;
  int _still, _moved;
  CMAcceleration _last;
}

- (BOOL)begin {
  framework("SpringBoardServices");
  void *kit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
  copyPowerInfo = dlsym(kit, "IOPSCopyPowerSourcesInfo");
  providingPower = dlsym(kit, "IOPSGetProvidingPowerSourceType");
  _springBoard = [NSClassFromString(@"SBSTestAutomationService") new];
  _motion = [CMMotionManager new];
  if (!copyPowerInfo || !providingPower || !_motion.accelerometerAvailable ||
      ![_springBoard respondsToSelector:@selector(setAmbientPresentationState:)]) {
    NSLog(@"no StandBy: SpringBoard's service, the power state or the accelerometer is missing");
    return NO;
  }
  _motion.accelerometerUpdateInterval = 0.2;
  _queue = NSOperationQueue.mainQueue;
  notify_register_dispatch("com.apple.springboard.lockstate", &_lockToken,
                           dispatch_get_main_queue(), ^(int t) { [self lockChanged]; });
  notify_register_dispatch("com.apple.system.powersources.source", &_powerToken,
                           dispatch_get_main_queue(), ^(int t) { [self powerChanged]; });
  [self lockChanged];
  [self powerChanged];
  return YES;
}

- (void)lockChanged {
  uint64_t state = 0;
  notify_get_state(_lockToken, &state);
  _locked = state != 0;
  [self tell];
}

// The accelerometer runs only on external power. With the screen off or the Always-On display it
// gives samples for a while after the phone moved (sensors/watch.h); else what was so stays so.
- (void)powerChanged {
  const BOOL power = externalPower();
  if (power == _motion.accelerometerActive) return;
  if (power) {
    [_motion startAccelerometerUpdatesToQueue:_queue
                                  withHandler:^(CMAccelerometerData *data, NSError *error) {
      if (data) [self moved:data.acceleration];
    }];
  } else {
    [_motion stopAccelerometerUpdates];
    _mounted = NO;
    _still = _moved = 0;
    [self tell];
  }
}

- (void)moved:(CMAcceleration)a {
  const BOOL still = fabs(a.x - _last.x) + fabs(a.y - _last.y) + fabs(a.z - _last.z) < 0.06;
  _last = a;
  // On its long side: within 20 degrees of level, and standing, not lying flat.
  const BOOL side = fabs(a.x) > 0.6 && fabs(a.y) < 0.34;
  _still = side && still ? _still + 1 : 0;
  _moved = side ? 0 : _moved + 1;
  if (!_mounted && _still >= 10) _mounted = YES;
  else if (_mounted && _moved >= 3) _mounted = NO;
  else return;
  [self tell];
}

- (void)tell {
  const BOOL present = _locked && _mounted;
  if (present == _told) return;
  _told = present;
  NSLog(@"StandBy: %@", present ? @"mounted" : @"not mounted");
  [_springBoard setAmbientPresentationState:present];
}
@end

// ---- the Always-On display ----

@interface AlwaysOn : NSObject
@end
@implementation AlwaysOn {
  BLSBacklight *_backlight;
}

- (BOOL)begin {
  framework("BacklightServices");
  _backlight = [NSClassFromString(@"BLSBacklight") sharedBacklight];
  if (![_backlight respondsToSelector:@selector(backlightState)] ||
      ![_backlight respondsToSelector:@selector(addObserver:)]) {
    NSLog(@"no Always-On state: BacklightServices is missing");
    return NO;
  }
  [_backlight addObserver:self];
  [self update];
  return YES;
}

- (void)update {
  dispatch_async(dispatch_get_main_queue(), ^{
    const long long state = self->_backlight.backlightState;
    if (state != 1) {
      unlink(kAlwaysOn);
      return;
    }
    mkdir(kDir, 0755);
    const int fd = open(kAlwaysOn, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) close(fd);
    else NSLog(@"%s: %s", kAlwaysOn, strerror(errno));
  });
}

- (void)backlight:(id)backlight didCompleteUpdateToState:(long long)state forEvent:(id)event {
  [self update];
}
- (void)backlight:(id)backlight
    didCompleteUpdateToState:(long long)state
                   forEvents:(id)events
               abortedEvents:(id)aborted {
  [self update];
}
@end

// ---- the interface's orientation ----

// Renamed into place: igsi-display reads it as it changes.
static void tellOrientation(long long orientation) {
  if (orientation < 1 || orientation > 4) return;
  mkdir(kDir, 0755);
  char next[sizeof kOrientation + 4];
  snprintf(next, sizeof next, "%s.new", kOrientation);
  const int fd = open(next, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  const char c = (char)('0' + orientation);
  if (fd < 0 || write(fd, &c, 1) != 1 || rename(next, kOrientation) != 0)
    NSLog(@"%s: %s", kOrientation, strerror(errno));
  if (fd >= 0) close(fd);
}

@interface Orientation : NSObject
@end
@implementation Orientation {
  FBSOrientationObserver *_observer;
}

- (BOOL)begin {
  framework("FrontBoardServices");
  _observer = [NSClassFromString(@"FBSOrientationObserver") new];
  if (![_observer respondsToSelector:@selector(setHandler:)] ||
      ![_observer respondsToSelector:@selector(activeInterfaceOrientation)]) {
    NSLog(@"no orientation: FrontBoardServices is missing");
    return NO;
  }
  [_observer setHandler:^(FBSOrientationUpdate *update) {
    const long long orientation = update.orientation;
    dispatch_async(dispatch_get_main_queue(), ^{ tellOrientation(orientation); });
  }];
  tellOrientation(_observer.activeInterfaceOrientation);
  return YES;
}
@end

int main(int argc, char **argv) {
  @autoreleasepool {
    unlink(kAlwaysOn);
    unlink(kOrientation);
    // Both ends are SpringBoard's: with a new one (a respring), start again, as launchd does.
    __block BOOL started = NO;
    int token;
    notify_register_dispatch("com.apple.springboard.finishedstartup", &token,
                             dispatch_get_main_queue(), ^(int t) {
      if (started) exit(0);
    });
    dispatch_source_t wait =
        dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(wait, DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC, NSEC_PER_SEC);
    static NSMutableArray *parts;
    parts = [NSMutableArray array];
    dispatch_source_set_event_handler(wait, ^{
      if (access(kHomeReady, F_OK) != 0) return;
      dispatch_source_cancel(wait);
      started = YES;
      Orientation *orientation = [Orientation new];
      if ([orientation begin]) [parts addObject:orientation];
      for (int i = 1; i < argc; i++) {
        id part = !strcmp(argv[i], "standby")     ? [StandBy new]
                  : !strcmp(argv[i], "always-on") ? [AlwaysOn new]
                                                  : nil;
        if ([part begin]) [parts addObject:part];
      }
    });
    dispatch_resume(wait);
    CFRunLoopRun();
  }
}
