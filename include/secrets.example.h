#pragma once
// Copy to include/secrets.h (git-ignored) and fill in. Empty WIFI_SSID or UPLOAD_URL disables uploading;
// recordings then stay queued on the device until it is configured.

#define WIFI_SSID ""
#define WIFI_PASS ""

// multipart/form-data POST endpoint, e.g. "http://192.168.99.200/voice-in". Use https:// on untrusted networks.
#define UPLOAD_URL ""
#define UPLOAD_TOKEN ""

// Sent as the X-Client header and "client" form field so the server can tell capture devices apart.
#define UPLOAD_CLIENT "voicedrop"

// Optional PEM root CA for https:// URLs. Leave empty to skip certificate checks (LAN testing only).
#define UPLOAD_CA_CERT ""
