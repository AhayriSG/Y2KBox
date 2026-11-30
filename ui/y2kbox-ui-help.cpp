/*
 * Y2KBox Help and informational dialogs.
 */

#include "qemu/osdep.h"
#include "ui/y2kbox-ui-help.h"
#include "ui/y2kbox-preferences.h"

#include "imgui.h"
#include <SDL.h>

void y2kbox_ui_render_help_dialogs(bool &show_restart_warning,
                                   bool &show_diagnostic_restart_warning,
                                   bool &show_boot_priority_restart_warning,
                                   bool &show_usage_guide,
                                   bool &hide_usage_guide,
                                   bool &usage_guide_save_error,
                                   bool &show_about)
{
    if (show_restart_warning) {
        ImGui::OpenPopup("Restart Required");
        show_restart_warning = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Restart Required")) {
        ImGui::TextWrapped("The HDD image setting has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the new boot disk selection to take effect.");
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (show_boot_priority_restart_warning) {
        ImGui::OpenPopup("Boot Priority Restart Required");
        show_boot_priority_restart_warning = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Boot Priority Restart Required")) {
        ImGui::TextWrapped("The boot priority preference has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the new BIOS boot order to take effect.");
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (show_diagnostic_restart_warning) {
        ImGui::OpenPopup("Diagnostic Logging Restart Required");
        show_diagnostic_restart_warning = false;
    }
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Diagnostic Logging Restart Required")) {
        ImGui::TextWrapped("The diagnostic logging preference has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the new diagnostic mode to take effect.");
        if (ImGui::Button("OK")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }


    if (show_usage_guide) {
        ImGui::SetNextWindowSize(ImVec2(600.0f, 400.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                                ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin("Y2KBox Usage Guide", &show_usage_guide)) {
            if (ImGui::BeginTabBar("UsageGuideTabs")) {
                if (ImGui::BeginTabItem("Usage")) {
                    ImGui::BeginChild("UsageGuideUsage", ImVec2(0.0f, 270.0f), false);
                    ImGui::TextWrapped("1. Create a virtual hard disk using qemu-img (which is not included with Y2KBox). Choose the size you want, for example 10 GB:");
                    ImGui::TextWrapped("qemu-img create -f qcow2 xp.qcow2 10G");
                    ImGui::Spacing();
                    ImGui::TextWrapped("2. In Y2KBox, open Settings > System > HDD Image and select the created .qcow2 file. Restart Y2KBox after changing the boot disk.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("3. Obtain the VirtIO driver floppy image virtio-win-0.1.141_x86.vfd:");
                    if (ImGui::Button("Open VirtIO 0.1.141 archive")) {
                        SDL_OpenURL("https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/archive/virtio-win-0.1.141-1/");
                    }
                    ImGui::TextWrapped("Keep this floppy attached during Windows XP installation. Press F6 during text-mode Setup to load an additional storage driver, then select the XP x86 VirtIO Block (viostor) driver. XP needs this boot-start driver to access and boot from the VirtIO system disk. Install the XP x86 NetKVM driver from the same floppy for networking. Keep the floppy mounted until both drivers are installed; you can eject it afterward.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("4. Select your Windows XP installation disc image from Machine > Mount/Eject Disc Image. Then open Settings > System > Boot Priority and choose CD-ROM > Hard Disk > Floppy before starting the installer. Keep the VirtIO floppy attached so you can press F6 during text-mode Setup and load the viostor driver.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("5. After Windows XP is installed, return to Settings > System > Boot Priority and select Hard Disk > CD-ROM > Floppy. This keeps the installed system disk first even when an installation or game disc is attached.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Changing Boot Priority takes effect the next time Y2KBox is launched.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("6. Install VMware Tools 10.0.12 to get the VMware SVGA II 12.01.08 display driver:");
                    if (ImGui::Button("Open VMware Tools 10.0.12 ISO")) {
                        SDL_OpenURL("https://packages.vmware.com/tools/frozen/windows/winPreVista.iso");
                    }
                    ImGui::TextWrapped("Tip: choose Custom setup and deselect everything except the SVGA Driver to avoid installing unnecessary VMware background services.");
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Additional Info")) {
                    ImGui::BeginChild("UsageGuideAdditional", ImVec2(0.0f, 270.0f), false);
                    ImGui::TextWrapped("Display refresh rate: In Windows XP, open Display Properties > Settings > Advanced > Monitor and set the refresh rate to the maximum available for the selected resolution and VMware SVGA display mode.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Mouse: Y2KBox supports and defaults to the PS/2 IntelliMouse. QEMU-emulated USB mouse/tablet devices are not recommended; USB absolute-coordinate/tablet and USB HID mouse paths can cause tracking, camera-recentering, or DirectInput compatibility problems in some XP-era games. In Control Panel > Mouse > Pointer Options, clear Enhance pointer precision to disable mouse acceleration.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Networking and retro web browsing: Install the XP x86 NetKVM driver from virtio-win-0.1.141_x86.vfd before using VirtIO networking.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("File transfer (guest to host): Until T20a is implemented, there is no direct shared-folder or copy/paste transfer. As a workaround, shut down Y2KBox completely, then use qemu-img.exe to convert the QCOW2 system disk to a dynamic VHDX file:");
                    ImGui::TextWrapped(".\\qemu-img.exe convert -f qcow2 \"source.qcow2\" -O vhdx -o subformat=dynamic \"guest-export.vhdx\"");
                    ImGui::TextWrapped("In Windows, right-click guest-export.vhdx and choose Mount. It appears as a drive in the host, so you can copy files out of the XP filesystem. Dismount the VHDX in Windows when finished. This is an offline export/copy, not a live shared folder; convert the QCOW2 again after later guest changes to export an updated copy.");
                    ImGui::TextWrapped("File transfer (host to guest): For now, create an ISO containing the host files and mount it through Machine > Mount/Eject Disc Image. T20a tracks future folder-based transfer options.");
                    ImGui::TextWrapped("For Protoweb in Internet Explorer, open Tools > Internet Options > Connections > LAN Settings, enable the proxy server, and enter wayback.protoweb.org with port 7851 as the HTTP proxy.");
                    ImGui::TextWrapped("Protoweb periodically changes its server list. If the proxy stops working, check the current server and proxy configuration; alternate servers and optional automatic proxy configuration may be listed there:");
                    if (ImGui::Button("Open Protoweb server and proxy settings")) {
                        SDL_OpenURL("https://protoweb.org/wiki/servers/");
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::Separator();
            if (ImGui::Checkbox("Do not show this again", &hide_usage_guide)) {
                if (!y2kbox_preferences_set_hide_usage_guide(hide_usage_guide)) {
                    usage_guide_save_error = true;
                    hide_usage_guide = !hide_usage_guide;
                } else {
                    usage_guide_save_error = false;
                }
            }
            if (usage_guide_save_error) {
                ImGui::TextWrapped("Could not save this preference to preferences.ini.");
            }
            ImGui::SameLine();
            if (ImGui::Button("Close")) {
                show_usage_guide = false;
            }
        }
        ImGui::End();
    }

    if (show_about) {
        ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("About Y2KBox", &show_about,
                         ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Y2KBox");
            ImGui::TextUnformatted("A Windows XP experience in a box.");
            ImGui::Separator();
            ImGui::TextUnformatted("QEMU + SDL2 + Dear ImGui");
            ImGui::TextUnformatted("Frontend integration preview");
        }
        ImGui::End();
    }

}
