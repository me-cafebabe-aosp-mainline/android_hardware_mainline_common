# Mainline Wi-Fi HAL

AOSP's Wi-Fi vendor service (`hardware/interfaces/wifi/aidl/default`) for
drivers that only have the kernel's own interface, cfg80211.

Android can use Wi-Fi without a vendor service, but not a hotspot after which
Wi-Fi works again: only with a service does it tell the station that the
hotspot took its interface.

## Use

In a device tree on `device/mainline/common`, set `TARGET_WIFI_HAL := mainline`.
Elsewhere, install the APEX `com.android.hardware.wifi.mainline`.

Then say in the board configuration what may run together:

```
# A station, and a hotspot beside it
WIFI_HAL_INTERFACE_COMBINATIONS := {{{STA}, 1}, {{AP}, 1}}

# A station or a hotspot, in turns on the same interface
WIFI_HAL_INTERFACE_COMBINATIONS := {{{STA}, 1}}, {{{AP}, 1}}
```

`iw phy`, under "valid interface combinations", shows what the driver allows:
the first needs one line with both `managed` and `AP`. The AOSP file
`wifi_feature_flags.cpp` describes the syntax.

## What works

- A station, a hotspot and the country code.
- A hotspot beside the station gets an interface of its own, which goes when
  the hotspot does.
- In turns, the station gets its address back after the hotspot. Android gives
  a hotspot a random one.
- What the driver says about itself: its version, the firmware's, and whether it
  has 5 GHz, TDLS, scheduled scans and random addresses while scanning.

Everything else a chip vendor's library could do is reported as unsupported.
Wi-Fi Direct, Wi-Fi Aware, two stations, a hotspot on two bands at once and a
packet filter are not implemented.

## Properties

| Property | Description |
|----------|-------------|
| `vendor.wifi.factory_address` | The device's Wi-Fi address, for drivers that do not know it. Not set: ask the driver. Not an address, such as `unknown`: Android is told that it is not known yet, and asks again. Android keeps the first address it gets, so set it to `unknown` before the service starts if the address comes later. |
| `wifi.interface` | Interface the driver makes by itself. Default `wlan0`. AOSP's service reads it too. |

The first property only answers Android's question. `wlanaddr`, in this
repository, gives an interface an address.

## Tested

| Driver | Firmware | Result |
|--------|----------|--------|
| ath10k, WCN3990 | WLAN.HL.3.0.2 | Station and hotspot together, and in turns |

## VTS

`VtsHalWifi*TargetTest`, on the device above:

| Program | Passed | Skipped | Failed |
|---------|--------|---------|--------|
| `VtsHalWifiTargetTest` | 3 | 0 | 0 |
| `VtsHalWifiChipTargetTest` | 31 | 23 | 0 |
| `VtsHalWifiStaIfaceTargetTest` | 6 | 18 | 1 |
| `VtsHalWifiApIfaceTargetTest` | 6 | 2 | 0 |
| `VtsHalWifiNanIfaceTargetTest` | 1 | 0 | 14 |
| `VtsHalWifiRttControllerTargetTest` | 1 | 10 | 0 |

The 15 failures ask for a packet filter (`CheckApfIsSupported`) and Wi-Fi Aware.
VTS needs both on a phone that says it launched with Android 17, and neither on
one that launched before Android 14.
