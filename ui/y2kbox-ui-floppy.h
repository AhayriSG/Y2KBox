#ifndef Y2KBOX_UI_FLOPPY_H
#define Y2KBOX_UI_FLOPPY_H
#include <string>

/* Optional second floppy drive (B:), as saved in preferences.ini. */
struct Y2KBoxFloppy2State {
    bool enabled = false;
    std::string image;
};

void y2kbox_ui_render_floppy_dialog(bool &show, std::string &directory,
                                    std::string &image, bool &image_missing,
                                    Y2KBoxFloppy2State &second,
                                    std::string &error);
#endif
