"""CrossFade Bluetooth LE Audio switch (custom_crossfade_audio_le in the env, platformio.ini [crossfade_audio]).

1: defines CROSSFADE_AUDIO_LE=1 and the link code's fixed settings, and adds the linker wraps src/leaudio needs.
0 or absent: adds nothing; the build is the wired-audio one (AudioOutputNoLe.cpp answers for the earbuds route).
"""
Import("env")

if str(env.GetProjectOption("custom_crossfade_audio_le", "0")).strip() == "1":
    env.Append(
        CPPDEFINES=[
            ("CROSSFADE_AUDIO_LE", 1),
            # The link code's settings as run on the earbuds: CIS on the 2M PHY, Flush Timeout 6, both buds,
            # the Sleep Clock Accuracy Updates feature bit claimed.
            ("BUILDB_CIS_PHY", 2),
            ("BUILDB_FT", 6),
            ("BUILDB_RIGHT", 1),
            ("BUILDA_CLAIM_SCA_UPD", 1),
        ],
        LINKFLAGS=[
            # src/leaudio/extscan.cpp: extended scanning and connecting beside a NimBLE host built without it.
            "-Wl,--wrap=esp_vhci_host_register_callback",
            "-Wl,--wrap=ble_hs_hci_cmd_tx",
            # src/leaudio/manager.cpp: the controller's configuration for the earbud link, and what it takes of RAM.
            "-Wl,--wrap=esp_bt_controller_init",
            # src/leaudio/manager.cpp: the earbud link is shut down before Wi-Fi starts, and may be started again
            # once Wi-Fi has stopped.
            "-Wl,--wrap=esp_wifi_init",
            "-Wl,--wrap=esp_wifi_start",
            "-Wl,--wrap=esp_wifi_stop",
            "-Wl,--wrap=esp_wifi_deinit",
        ],
    )
    print("crossfade_audio_le.py: Bluetooth LE Audio is in this build (CROSSFADE_AUDIO_LE=1)")
