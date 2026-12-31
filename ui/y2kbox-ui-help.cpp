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
        ImGui::TextWrapped("The system setting has been saved.");
        ImGui::TextWrapped("Restart Y2KBox for the change to take effect.");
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
                    ImGui::BeginChild("UsageGuideUsage", ImVec2(0.0f, 0.0f), false);
                    ImGui::TextWrapped("1. Create a virtual hard disk using qemu-img (which is not included with Y2KBox). Choose the size you want, for example 10 GB:");
                    ImGui::TextWrapped("qemu-img create -f qcow2 xp.qcow2 10G");
                    ImGui::Spacing();
                    ImGui::TextWrapped("2. Before restarting Y2KBox, configure the system disk, attach both installation images, and set the boot priority:");
                    ImGui::BulletText("Open Settings > System > HDD Image and select the created .qcow2 file.");
                    ImGui::BulletText("Obtain virtio-win-0.1.141_x86.vfd and attach it through Machine > Mount/Eject Floppy Image. Keep it attached during installation.");
                    if (ImGui::Button("Open VirtIO 0.1.141 archive")) {
                        SDL_OpenURL("https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/archive-virtio/virtio-win-0.1.141-1/");
                    }
                    ImGui::BulletText("Select your Windows XP installation disc image through Machine > Mount/Eject Disc Image.");
                    ImGui::BulletText("Open Settings > System > Boot Priority and choose CD-ROM > Hard Disk > Floppy so the VM starts from the XP installation disc.");
                    ImGui::TextWrapped("Restart Y2KBox after completing these settings. The system disk and boot priority changes take effect on the next launch.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Installing Windows XP");
                    ImGui::Spacing();
                    ImGui::TextWrapped("3. Start the VM and begin Windows XP Setup. During text-mode Setup, press F6 to load an additional storage driver, then select the XP x86 VirtIO Block (viostor) driver from the attached floppy. XP Setup needs this boot-start driver to access the VirtIO system disk. Continue with the installation.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("After Windows XP Setup has completed, open Settings > System > Boot Priority and select Hard Disk > CD-ROM > Floppy. This keeps the installed system disk first instead of starting the installer again.");
                    ImGui::TextWrapped("Restart Y2KBox to apply the new boot priority and boot into the installed Windows XP system.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("4. After Windows XP has booted from the system disk, install the XP x86 VirtIO Net (NetKVM) driver from the same floppy. Once both viostor and NetKVM are installed, eject the floppy through Machine > Mount/Eject Floppy Image.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("5. Install VMware Tools 10.0.12 to get the VMware SVGA II 12.01.08 display driver:");
                    if (ImGui::Button("Open VMware Tools 10.0.12 ISO")) {
                        SDL_OpenURL("https://packages.vmware.com/tools/frozen/windows/winPreVista.iso");
                    }
                    ImGui::TextWrapped("Tip: choose Custom setup and deselect everything except the SVGA Driver to avoid installing unnecessary VMware background services.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("6. (Recommended) Install Y2KBox Guest Tools once: open Settings > Display, click Insert Y2KBox Guest Tools Disc, then run Y2KBoxTools.exe inside Windows XP. Guest Tools do more than select a GPU identity: they help eligible games recognize hardware acceleration and include targeted Direct3D 6 color-keyed texture, Direct3D 8/9, and 8-bpp DirectDraw compatibility fixes, plus optional graphics diagnostics. They work alongside the VMware SVGA II driver and do not replace it. Update Guest Tools whenever you update Y2KBox. You can change GPU identity profiles at any time under Settings > Display.");
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Additional Info")) {
                    ImGui::BeginChild("UsageGuideAdditional", ImVec2(0.0f, 0.0f), false);
                    ImGui::TextUnformatted("Display");
                    ImGui::Separator();
                    ImGui::TextWrapped("Refresh rate: In Windows XP, open Display Properties > Settings > Advanced > Monitor and choose a higher refresh rate if you would like smoother motion. Available refresh rates depend on the selected resolution and VMware SVGA display mode.");

                    ImGui::Spacing();
                    ImGui::TextUnformatted("ReShade");
                    ImGui::Separator();
                    ImGui::TextWrapped("To use ReShade with Y2KBox, extract ReShade into the Y2KBox application directory and rename the extracted ReShade.dll to d3d9.dll. The VGA CRT preset requires this DLL rename to work.");
                    if (ImGui::Button("Download VGA CRT ReShade preset")) {
                        SDL_OpenURL("https://raw.githubusercontent.com/AhayriSG/Y2KBox/main/tools/VGA%20CRT%20shader%20preset%20(fx).tar.gz");
                    }
                    ImGui::TextWrapped("Guest hardware cursors are composited directly into the guest display viewport and driven with raw 1:1 relative mouse input while grabbed, so ReShade bezel/curvature/scaling presets transform the guest display and guest cursor together without host-cursor misalignment. Ungrab the mouse (Ctrl+Alt+G) before interacting with ReShade's own overlay UI.");

                    ImGui::Spacing();
                    ImGui::TextUnformatted("Mouse");
                    ImGui::Separator();
                    ImGui::TextWrapped("Y2KBox uses grab-only 1:1 relative mouse tracking over the PS/2 IntelliMouse. Press Ctrl+Alt+G to grab or release the mouse in both windowed and fullscreen modes; while ungrabbed, the host mouse only controls the Y2KBox window and top menu bar, and while grabbed, all mouse input goes strictly to Windows XP. QEMU-emulated USB mouse/tablet devices are not used by default because USB absolute-coordinate/tablet and USB HID mouse paths can cause tracking, camera-recentering, or DirectInput compatibility problems in some XP-era games. In Control Panel > Mouse > Pointer Options, clear Enhance pointer precision to disable mouse acceleration.");
                    ImGui::TextWrapped("You can optionally increase the PS/2 mouse sample rate to improve mouse responsiveness. Logitech MouseWare provides a setting for adjusting the sample rate.");
                    if (ImGui::Button("Download Logitech MouseWare")) {
                        SDL_OpenURL("https://www.dell.com/support/home/en-us/drivers/driversdetails?driverid=r15032");
                    }

                    ImGui::Spacing();
                    ImGui::TextUnformatted("File Transfer");
                    ImGui::Separator();
                    ImGui::TextWrapped("Host-Guest Transfer: Under Settings > System, choose Read-only or Read-write to enable the feature and unlock the host directory picker (choose OFF to disable it). Y2KBox attaches the selected host directory as a virtual FAT disk when the VM starts: Read-only exposes the folder for host-to-guest copying, while Read-write enables bidirectional file copying.");
                    ImGui::TextWrapped("This is startup-attached transfer, not live folder synchronization. Host-side changes made after Y2KBox starts become available to the guest on the next Y2KBox launch. While the VM is running, treat the selected host directory as guest-owned and do not modify its contents from the host. In Read-write mode, some guest-to-host changes may appear immediately; others may become visible after Y2KBox closes.");
                    ImGui::TextWrapped("Virtual FAT limitations: the QEMU VVFAT FAT16 disk is about 504 MiB, so larger or entry-heavy folders may not fit. If startup reports that the directory does not fit, close Y2KBox and edit [System] HostTransferDirectory in preferences.ini to select a smaller folder, or remove files from the selected folder. Use ASCII filenames; in Read-write mode, writable VVFAT is beta/testing functionality—do not run Y2KBox with -snapshot and do not rely on VM snapshots or loadvm with it enabled.");

                    ImGui::Spacing();
                    ImGui::TextUnformatted("Offline QCOW2 Export");
                    ImGui::Separator();
                    ImGui::TextWrapped("If you prefer offline access to the guest system disk, shut down Y2KBox completely and use qemu-img.exe to convert the QCOW2 disk to a dynamic VHDX file:");
                    ImGui::TextWrapped(".\\qemu-img.exe convert -f qcow2 \"source.qcow2\" -O vhdx -o subformat=dynamic \"guest-export.vhdx\"");
                    ImGui::TextWrapped("In Windows, right-click guest-export.vhdx and choose Mount. It appears as a drive in the host, so you can copy files out of the XP filesystem. Dismount the VHDX in Windows when finished. This is an offline export/copy; convert the QCOW2 again after later guest changes to export an updated copy.");
                    ImGui::TextWrapped("For host-to-guest transfer without the Host-Guest Transfer disk, you can also create an ISO containing the files on the host, then mount it through Machine > Mount/Eject Disc Image. Windows XP can access the files from the emulated Disc Drive.");

                    ImGui::Spacing();
                    ImGui::TextUnformatted("Disc Images and Copy Protection");
                    ImGui::Separator();
                    ImGui::TextWrapped("The integrated GUI supports mounting and ejecting ISO and BIN/CUE images through the existing IDE Disc Drive, including while the VM is running.");
                    ImGui::TextWrapped("The BIN/CUE implementation parses CUE sheets with the supported track modes, backing-file types, and flags (including DCP), and supports multi-file and multi-disc image sets.");
                    ImGui::TextWrapped("Daemon Tools 3.47 is an optional in-guest workaround for games that use copy-protection methods the emulated CD-ROM may not reproduce correctly.");

                    ImGui::Spacing();
                    ImGui::TextUnformatted("Retro Web Browsing");
                    ImGui::Separator();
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
        ImGui::SetNextWindowSize(ImVec2(540.0f, 560.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                                ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin("About Y2KBox", &show_about)) {
            ImGui::TextUnformatted("Y2KBox");
            ImGui::TextUnformatted("A Windows XP experience in a box.");
            ImGui::TextUnformatted("Version 0.1.4");
            ImGui::Separator();

            ImGui::BeginChild("AboutY2KBoxContent", ImVec2(0.0f, 430.0f),
                              true);
            ImGui::TextWrapped(
                "Y2KBox is a heavily AI-assisted, free and open-source hobby "
                "project focused on bringing back the Windows XP PC gaming "
                "experience.");
            ImGui::Spacing();
            ImGui::TextWrapped(
                "The project is currently focused on Windows XP. In the "
                "future, we hope to explore the Windows Vista era and its "
                "distinctive Frutiger Aero aesthetic. This is a future "
                "direction, not a feature commitment.");
            ImGui::Spacing();

            ImGui::TextUnformatted("Free software, always");
            ImGui::Separator();
            ImGui::TextWrapped(
                "Y2KBox is provided completely free of charge. No one should "
                "sell this software or ask you to pay for Y2KBox itself. "
                "Please be cautious of unofficial paid downloads or "
                "fundraising requests made in the project's name.");
            ImGui::Spacing();
            ImGui::TextWrapped(
                "If you would like to support the wider free and open-source "
                "software community, consider supporting the independent "
                "projects and developers whose work makes software like "
                "Y2KBox possible.");
            ImGui::Spacing();

            ImGui::TextUnformatted("Acknowledgements");
            ImGui::Separator();
            ImGui::TextWrapped(
                "We appreciate the free and open-source software community "
                "and the developers who generously share their code, "
                "knowledge, tools, and contributions. Y2KBox builds on the "
                "work of many projects and contributors; their efforts are "
                "gratefully acknowledged.");
            ImGui::Spacing();
            ImGui::TextWrapped(
                "Development references and project acknowledgements:");
            if (ImGui::Button("Open development references")) {
                SDL_OpenURL(
                    "https://github.com/AhayriSG/Y2KBox/blob/main/docs/HANDOFF.md#9-references-and-resources-for-development");
            }
            ImGui::EndChild();

            ImGui::Separator();
            ImGui::TextDisabled("Y2KBox - An independent hobby project");
            ImGui::SameLine();
            if (ImGui::Button("Close")) {
                show_about = false;
            }
        }
        ImGui::End();
    }

}
