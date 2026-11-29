// Moves Ares' game window near the top-left of the second display (the main one if there is only
// one), brings it to the front, then gives focus back to the app that had it, so test runs stay visible
// without taking the keyboard. Needs Accessibility permission for whatever runs osascript.
ObjC.import('AppKit');

function run() {
    var screens = $.NSScreen.screens;
    var main = screens.objectAtIndex(0).frame;
    var target = screens.count > 1 ? screens.objectAtIndex(1).frame : main;
    // NSScreen frames have a bottom-left origin; window positions are top-left of the main display.
    var x = target.origin.x + 40;
    var y = main.size.height - (target.origin.y + target.size.height) + 40;

    var events = Application('System Events');
    var previous = events.processes.whose({ frontmost: true })[0].name();
    var ares = events.processes.byName('ares');
    var windows = ares.windows();
    for (var i = 0; i < windows.length; i++) {
        if (windows[i].name() && windows[i].size()[1] > 200) {
            windows[i].position = [x, y];
        }
    }
    ares.frontmost = true;
    delay(0.3);
    if (previous !== 'ares') {
        events.processes.byName(previous).frontmost = true;
    }
}
