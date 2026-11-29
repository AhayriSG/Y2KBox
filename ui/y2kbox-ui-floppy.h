#ifndef Y2KBOX_UI_FLOPPY_H
#define Y2KBOX_UI_FLOPPY_H
#include <string>
void y2kbox_ui_render_floppy_dialog(bool &show, std::string &directory,
                                    std::string &image, bool &image_missing,
                                    std::string &error);
#endif
