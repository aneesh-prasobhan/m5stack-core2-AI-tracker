# How omp generates OAuth tokens for Claude and Kimi

This documents how [omp (oh-my-pi)](https://github.com/can1357/oh-my-pi) obtains
and refreshes OAuth access tokens for Anthropic (Claude) and Kimi Code, and how
those tokens end up in `include/secrets.h` for this project.

## Overview

omp stores OAuth credentials in a local SQLite database at
`~/.omp/agent/agent.db` in the `auth_credentials` table. Each row holds a JSON
blob with `access` (access token), `refresh` (refresh token), `expires` (epoch
ms), and provider-specific identity fields.

The agent reads these tokens at runtime via:

```sql
SELECT provider, data FROM auth_credentials
WHERE provider IN ('kimi-code', 'anthropic')
```

Source: [`packages/ai/src/auth-storage.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/auth-storage.ts)

---

## Anthropic (Claude) -- Authorization Code + PKCE

**Flow type:** OAuth 2.0 Authorization Code with PKCE (S256)

**Source:** [`packages/ai/src/registry/oauth/anthropic.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/anthropic.ts)

### Endpoints

| Purpose        | URL                                              |
|----------------|--------------------------------------------------|
| Authorize      | `https://claude.ai/oauth/authorize`              |
| Token exchange | `https://api.anthropic.com/v1/oauth/token`       |
| Bootstrap      | `https://api.anthropic.com/api/claude_cli/bootstrap` |

### Login flow

1. **Generate PKCE pair** -- a random `code_verifier` and its SHA-256
   `code_challenge`.
   ([`pkce.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/pkce.ts))

2. **Start local callback server** on port `54545` at path `/callback`.
   ([`callback-server.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/callback-server.ts))

3. **Build authorize URL** and open it in the browser:
   ```
   https://claude.ai/oauth/authorize?
     code=true&
     client_id=9d1c250a-e61b-44d9-88ed-5944d1962f5e&
     response_type=code&
     redirect_uri=http://localhost:54545/callback&
     scope=org:create_api_key user:profile user:inference
           user:sessions:claude_code user:mcp_servers user:file_upload&
     code_challenge=<S256 challenge>&
     code_challenge_method=S256&
     state=<random>
   ```

4. **User authorizes** in browser. Claude.ai redirects to
   `http://localhost:54545/callback?code=<code>&state=<state>`.

5. **Exchange code for tokens** -- POST to `https://api.anthropic.com/v1/oauth/token`:
   ```json
   {
     "grant_type": "authorization_code",
     "client_id": "9d1c250a-e61b-44d9-88ed-5944d1962f5e",
     "code": "<authorization_code>",
     "state": "<state>",
     "redirect_uri": "http://localhost:54545/callback",
     "code_verifier": "<verifier>"
   }
   ```

6. **Response** contains `access_token` (prefixed `sk-ant-oat01-`),
   `refresh_token` (prefixed `sk-ant-ort01-`), and `expires_in` (seconds).

7. **Resolve identity** from the token response's inline `account` /
   `organization` fields, or fall back to
   `GET /api/claude_cli/bootstrap?entrypoint=cli&model=claude-opus-4-8`.

### Token refresh

POST to `https://api.anthropic.com/v1/oauth/token`:
```json
{
  "grant_type": "refresh_token",
  "client_id": "9d1c250a-e61b-44d9-88ed-5944d1962f5e",
  "refresh_token": "<refresh_token>"
}
```
With headers:
- `anthropic-beta: oauth-2025-04-20`
- `User-Agent: anthropic-sdk-typescript/0.94.0 userOAuthProvider`

### Token lifetime

- Access tokens expire per `expires_in` (typically 8 hours), with a 5-minute
  skew subtracted.
- **The entire grant family expires ~30 days after the initial login**,
  regardless of refresh rotations. After that, only a fresh interactive login
  recovers the credential.
  ([`anthropic-constants.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/anthropic-constants.ts))

### Provider definition

[`packages/ai/src/registry/anthropic.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/anthropic.ts)

---

## Kimi Code -- Device Authorization Grant (RFC 8628)

**Flow type:** OAuth 2.0 Device Authorization Grant

**Source:** [`packages/ai/src/registry/oauth/kimi.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/kimi.ts)

### Endpoints

| Purpose              | URL                                                    |
|----------------------|--------------------------------------------------------|
| Device authorization | `https://auth.kimi.com/api/oauth/device_authorization` |
| Token exchange/refresh | `https://auth.kimi.com/api/oauth/token`              |
| User verification    | `https://www.kimi.com/code/authorize_device`           |

### Login flow

1. **Request device authorization** -- POST to
   `https://auth.kimi.com/api/oauth/device_authorization`:
   ```
   Content-Type: application/x-www-form-urlencoded
   client_id=17e5f671-d194-4dfb-9706-5516cb48c098
   ```
   Plus Kimi-specific headers:
   - `User-Agent: KimiCLI/<version>`
   - `X-Msh-Platform: kimi_cli`
   - `X-Msh-Device-Id: <persistent UUID from ~/.omp/agent/kimi-device-id>`
   - `X-Msh-Device-Name`, `X-Msh-Device-Model`, `X-Msh-Os-Version`

2. **Response** contains:
   - `user_code` -- short code to display (e.g. `ABCD-EFGH`)
   - `device_code` -- opaque code for polling
   - `verification_uri` -- `https://www.kimi.com/code/authorize_device`
   - `expires_in`, `interval`

3. **User visits** `https://www.kimi.com/code/authorize_device?user_code=ABCD-EFGH`
   and approves the device.

4. **Poll for token** -- POST to `https://auth.kimi.com/api/oauth/token`:
   ```
   Content-Type: application/x-www-form-urlencoded
   client_id=17e5f671-d194-4dfb-9706-5516cb48c098&
   device_code=<device_code>&
   grant_type=urn:ietf:params:oauth:grant-type:device_code
   ```
   Polls every `interval` seconds (default 5s). Handles:
   - `authorization_pending` -- keep polling
   - `slow_down` -- increase interval by 5s
   - `expired_token` / `access_denied` -- abort

5. **Success response** contains `access_token` (a JWT), `refresh_token`
   (also a JWT), `expires_in`.

6. **Parse JWT** to extract `user_id` / `sub` for `accountId`.

### Token refresh

POST to `https://auth.kimi.com/api/oauth/token`:
```
Content-Type: application/x-www-form-urlencoded
grant_type=refresh_token&
refresh_token=<refresh_token>&
client_id=17e5f671-d194-4dfb-9706-5516cb48c098
```
Same Kimi device headers included.

### Token lifetime

- Access tokens are short-lived JWTs (~15 minutes based on observed
  `exp` claims), with a 5-minute skew subtracted.
- Refresh tokens have a longer lifetime; omp's auth-broker background
  refresher handles rotation automatically.

### Provider definition

[`packages/ai/src/registry/kimi-code.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/kimi-code.ts)

---

## Credential storage shape

Both providers store credentials as JSON in `auth_credentials.data`:

```typescript
type OAuthCredentials = {
  access: string;       // the bearer token used in API calls
  refresh: string;      // refresh token for rotation
  expires: number;      // epoch ms (with 5min skew already subtracted)
  accountId?: string;   // user identifier
  email?: string;       // Anthropic only
  orgId?: string;       // Anthropic only (workspace UUID)
  orgName?: string;     // Anthropic only
  authorizedAt?: number; // epoch ms of initial login
};
```

Source: [`packages/ai/src/registry/oauth/types.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/types.ts)

---

## How this project uses them

The omp agent reads `access` tokens from `~/.omp/agent/agent.db` and writes
them into `include/secrets.h` as `SECRET_CLAUDE_TOKEN` and `SECRET_KIMI_API_KEY`.
The ESP32 firmware sends them as `Authorization: Bearer <token>` headers.

**Important:** These are short-lived OAuth access tokens, not static API keys.
They expire and must be refreshed. omp's built-in auth-broker handles refresh
automatically for its own use, but the M5Stack cannot refresh them on its own.

### CLI commands

```sh
# Interactive login (opens browser / shows device code)
omp auth-broker login anthropic
omp auth-broker login kimi-code

# List available providers
omp auth-broker list

# Check credential status
omp auth-broker status
```

---

## Key source files

| File | Purpose |
|------|---------|
| [`registry/oauth/anthropic.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/anthropic.ts) | Anthropic PKCE OAuth flow |
| [`registry/oauth/kimi.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/kimi.ts) | Kimi device-code OAuth flow |
| [`registry/oauth/types.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/types.ts) | `OAuthCredentials` type definition |
| [`registry/oauth/callback-server.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/callback-server.ts) | Local HTTP callback server for PKCE flows |
| [`registry/oauth/pkce.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/oauth/pkce.ts) | PKCE verifier/challenge generation |
| [`registry/anthropic.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/anthropic.ts) | Anthropic provider definition |
| [`registry/kimi-code.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/registry/kimi-code.ts) | Kimi provider definition |
| [`auth-storage.ts`](https://github.com/can1357/oh-my-pi/blob/main/packages/ai/src/auth-storage.ts) | SQLite credential store |
