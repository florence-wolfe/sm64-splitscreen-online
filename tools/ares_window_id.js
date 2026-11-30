// Prints the window number of Ares' game window, for `screencapture -l`. Ares also keeps an untitled,
// hidden 500x500 window, so pick the largest on-screen window that has a title. With a process ID
// argument, only that Ares instance's windows count.
ObjC.import('CoreGraphics');

function run(argv) {
    var pid = argv.length ? Number(argv[0]) : 0;
    var info = ObjC.castRefToObject($.CGWindowListCopyWindowInfo($.kCGWindowListOptionAll, 0));
    var wins = ObjC.deepUnwrap(info).filter(function (w) {
        return w.kCGWindowOwnerName === 'ares' && w.kCGWindowLayer === 0 && w.kCGWindowIsOnscreen &&
            w.kCGWindowName && (!pid || w.kCGWindowOwnerPID === pid);
    });
    wins.sort(function (a, b) {
        return b.kCGWindowBounds.Width * b.kCGWindowBounds.Height - a.kCGWindowBounds.Width * a.kCGWindowBounds.Height;
    });
    return wins.length ? String(wins[0].kCGWindowNumber) : '';
}
