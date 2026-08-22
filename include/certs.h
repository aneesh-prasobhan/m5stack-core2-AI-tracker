#pragma once

// Root CA bundle for the HTTPS endpoints. Several roots so the device
// survives a server-side CA rotation.
extern const char CA_BUNDLE[];
