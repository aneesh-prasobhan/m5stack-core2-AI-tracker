#pragma once

// Root CA bundle for HTTPS endpoints (api.anthropic.com, api.moonshot.ai).
// Multiple roots so the device survives a server-side CA rotation:
//   GlobalSign Root CA      — current api.anthropic.com anchor (expires 2028-01-28)
//   ISRG Root X1            — Let's Encrypt, common rotation target (expires 2035-06-04)
//   DigiCert Global Root G2 — common rotation target (expires 2038-01-15)
extern const char CA_BUNDLE[];
