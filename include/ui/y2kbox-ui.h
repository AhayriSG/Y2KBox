#ifndef Y2KBOX_UI_H
#define Y2KBOX_UI_H

#include <SDL.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool y2kbox_ui_init(SDL_Window *window, SDL_Renderer *renderer);
void y2kbox_ui_shutdown(void);
void y2kbox_ui_set_grabbed(bool grabbed);
int y2kbox_ui_get_menu_bar_height(void);
void y2kbox_ui_process_event(const SDL_Event *event);
bool y2kbox_ui_wants_capture_keyboard(void);
bool y2kbox_ui_wants_capture_mouse(void);
bool y2kbox_ui_has_active_overlay(void);
bool y2kbox_ui_needs_render(SDL_Renderer *renderer);
void y2kbox_ui_render(SDL_Renderer *renderer, int window_width,
                     int window_height);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_UI_H */
