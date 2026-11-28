/*
 * Y2KBox SDL2 + Dear ImGui frontend bootstrap.
 *
 * Dear ImGui is distributed under the MIT license. The upstream revision
 * and selected backend sources are pinned in subprojects/imgui.wrap.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui.h"

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

static bool y2kbox_ui_initialized;
static bool y2kbox_ui_show_about;

extern "C" bool y2kbox_ui_init(SDL_Window *window, SDL_Renderer *renderer)
{
    if (y2kbox_ui_initialized) {
        return true;
    }
    if (window == nullptr || renderer == nullptr) {
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();

    if (!ImGui_ImplSDL2_InitForSDLRenderer(window, renderer)) {
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplSDLRenderer2_Init(renderer)) {
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    y2kbox_ui_show_about = false;
    y2kbox_ui_initialized = true;
    return true;
}

extern "C" void y2kbox_ui_shutdown(void)
{
    if (!y2kbox_ui_initialized) {
        return;
    }

    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();

    y2kbox_ui_initialized = false;
    y2kbox_ui_show_about = false;
}

extern "C" void y2kbox_ui_process_event(const SDL_Event *event)
{
    if (y2kbox_ui_initialized && event != nullptr) {
        ImGui_ImplSDL2_ProcessEvent(event);
    }
}

extern "C" bool y2kbox_ui_wants_capture_keyboard(void)
{
    return y2kbox_ui_initialized && ImGui::GetIO().WantCaptureKeyboard;
}

extern "C" bool y2kbox_ui_wants_capture_mouse(void)
{
    return y2kbox_ui_initialized && ImGui::GetIO().WantCaptureMouse;
}

extern "C" void y2kbox_ui_render(SDL_Renderer *renderer, int logical_width,
                                int logical_height)
{
    int mouse_x;
    int mouse_y;
    float logical_mouse_x;
    float logical_mouse_y;

    if (!y2kbox_ui_initialized || renderer == nullptr ||
        logical_width <= 0 || logical_height <= 0) {
        return;
    }

    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)logical_width, (float)logical_height);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

    SDL_GetMouseState(&mouse_x, &mouse_y);
    SDL_RenderWindowToLogical(renderer, mouse_x, mouse_y,
                              &logical_mouse_x, &logical_mouse_y);
    io.AddMousePosEvent(logical_mouse_x, logical_mouse_y);

    ImGui::NewFrame();

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Y2KBox")) {
            if (ImGui::MenuItem("About")) {
                y2kbox_ui_show_about = true;
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Machine")) {
            ImGui::MenuItem("Start / Resume", nullptr, false, false);
            ImGui::MenuItem("Pause", nullptr, false, false);
            ImGui::MenuItem("Reset", nullptr, false, false);
            ImGui::MenuItem("Power Off", nullptr, false, false);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Settings")) {
            ImGui::MenuItem("Display", nullptr, false, false);
            ImGui::MenuItem("Diagnostics", nullptr, false, false);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("About Y2KBox")) {
                y2kbox_ui_show_about = true;
            }
            ImGui::EndMenu();
        }

        ImGui::SameLine(logical_width - 96.0f);
        ImGui::TextUnformatted("GUI Preview");
        ImGui::EndMainMenuBar();
    }

    if (y2kbox_ui_show_about) {
        ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("About Y2KBox", &y2kbox_ui_show_about,
                         ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Y2KBox");
            ImGui::TextUnformatted("A Windows XP experience in a box.");
            ImGui::Separator();
            ImGui::TextUnformatted("QEMU + SDL2 + Dear ImGui");
            ImGui::TextUnformatted("Frontend integration preview");
        }
        ImGui::End();
    }

    ImGui::Render();
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
}
