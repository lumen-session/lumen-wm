/* Says over and over that the keyboard's map is another, as X does when a key
   of another keyboard is pressed: until it is killed */
#include <X11/Xlib.h>
#include <unistd.h>

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    XEvent e = { 0 };

    if (!d) return 1;
    e.xmapping.type = MappingNotify;
    e.xmapping.request = MappingKeyboard;
    e.xmapping.first_keycode = 8;
    e.xmapping.count = 248;
    for (;;) {
        XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask,
                   &e);
        XSync(d, False);
        usleep(3000);
    }
}
