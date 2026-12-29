# AGENTS.md - Mainline Wi-Fi HAL

> See the repository root `AGENTS.md` (`hardware/mainline/common/AGENTS.md`)
> and `docs/` for shared code style, formatting, workflow, and commit
> conventions. This file only covers what's specific to this directory.

Read `README.md` first: it has the properties and the interface combinations.

## Architecture

The service itself is AOSP's, linked in as `android.hardware.wifi-service-lib`.
Only two parts are ours:

- **ChipLibrary.cpp**: the "legacy HAL" function table that a chip vendor's
  library fills. AOSP's `WifiLegacyHalFactory` looks up
  `init_wifi_vendor_hal_func_table` with `dlsym(RTLD_DEFAULT)` before it reads
  `/vendor/etc/wifi/vendor_hals`, so it is built into the executable and
  exported from it. Without the `ldflags` in `Android.bp` it is not found.
- **service.cpp**: AOSP's `main()` with another `InterfaceTool`, for the
  factory address.

## Hard rules

- No driver, chip or device names in the code. What differs between devices is
  a property, or `WIFI_HAL_INTERFACE_COMBINATIONS`.
- Do not report success for something that is not done, also not to pass a
  test. Android relies on it: a keepalive offload that sends nothing drops VPN
  connections, and a packet filter that does not filter wakes the device.
- Take features from the driver (`NL80211_CMD_GET_WIPHY`), never from a list of
  chips.
- Interface handles are pointers to the names in `names`. Never remove one.
- Only delete interfaces that were added here. The driver does not make its own
  ones again.
- Keep the service name `vendor.wifi_hal_legacy`, AOSP's.
- The service is only installed through the APEX in `apex/`. Its manifest name is
  AOSP's, `com.android.hardware.wifi`, and the paths in the init file use it.
- `WIFI_HAL_INTERFACE_COMBINATIONS` is compiled into AOSP's library. It can not
  be read from the driver at run time.

## References

- AOSP service: `hardware/interfaces/wifi/aidl/default/`
- AOSP APEX: `hardware/interfaces/wifi/apex/`
- Function table: `hardware/interfaces/wifi/legacy_headers/include/hardware_legacy/wifi_hal.h`
- VTS: `hardware/interfaces/wifi/aidl/vts/`
