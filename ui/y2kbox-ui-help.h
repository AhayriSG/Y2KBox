/*
 * Y2KBox Help and informational dialog interface.
 */

#ifndef Y2KBOX_UI_HELP_H
#define Y2KBOX_UI_HELP_H

void y2kbox_ui_render_help_dialogs(bool &show_restart_warning,
                                   bool &show_diagnostic_restart_warning,
                                   bool &show_boot_priority_restart_warning,
                                   bool &show_usage_guide,
                                   bool &hide_usage_guide,
                                   bool &usage_guide_save_error,
                                   bool &show_about);

#endif
