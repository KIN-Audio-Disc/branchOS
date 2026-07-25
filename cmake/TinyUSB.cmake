# The AmbiqSuite 5.1.0 TinyUSB snapshot and Apollo5 DCD are intentionally
# vendored now. UAC2 descriptors and board PHY validation remain gated because
# exposing an invalid USB audio device is worse than an explicit build stop.
message(FATAL_ERROR
    "AP510_ENABLE_USB_AUDIO is not hardware-ready yet. "
    "The pinned stack is in third_party/tinyusb; implement/validate the "
    "Apollo510DL USB PHY and UAC2 descriptors before enabling this option.")
