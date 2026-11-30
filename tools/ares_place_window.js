// Moves Ares' game window near the top-left of the second display (the main one if there is only
// one), brings it to the front, then gives focus back to the app that had it, so test runs stay visible
// without taking the keyboard. Needs Accessibility permission for whatever runs osascript.
// Arguments: [process ID [slot]]: only that Ares instance, and slot N goes N window heights further
// down, so two instances stack instead of covering each other.
ObjC.import('AppKit');

function run(argv) {
    var pid = argv.length ? Number(argv[0]) : 0;
    var slot = argv.length > 1 ? Number(argv[1]) : 0;
    var screens = $.NSScreen.screens;
    var main = screens.objectAtIndex(0).frame;
    var target = screens.count > 1 ? screens.objectAtIndex(1).frame : main;
    // NSScreen frames have a bottom-left origin; window positions are top-left of the main display.
    var x = target.origin.x + 40;
    var y = main.size.height - (target.origin.y + target.size.height) + 40;

    var events = Application('System Events');
    var previous = events.processes.whose({ frontmost: true })[0].name();
    var ares = pid ? events.processes.whose({ unixId: pid })[0] : events.processes.byName('ares');
    var windows = ares.windows();
    for (var i = 0; i < windows.length; i++) {
        var size = windows[i].size();
        if (windows[i].name() && size[1] > 200) {
            windows[i].position = [x, y + slot * (size[1] + 20)];
        }
    }
    ares.frontmost = true;
    delay(0.3);
    if (previous !== 'ares') {
        events.processes.byName(previous).frontmost = true;
    }
}
