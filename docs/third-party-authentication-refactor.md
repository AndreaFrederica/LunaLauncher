# Third-party authentication repair plan

This checklist tracks fixes to the Prism 12 / Luna third-party authentication path. OAuth is provider-specific: it must not be inferred from token text or modeled as a flag on an otherwise standard Yggdrasil session.

## Verified protocol facts

- Standard authlib-injector login and token refresh are separate Yggdrasil API operations. A refresh may bind `selectedProfile`; a valid token validation response is exactly HTTP 204. See the [Yggdrasil server specification](https://yushijinhun.github.io/authlib-injector/en/yggdrasil-server-technical-specification.html).
- LittleSkin Yggdrasil Connect is a separate OAuth device flow. It requires an app client ID and a device-flow allowlist. The OAuth bearer token is used to read profiles and then create a distinct Minecraft/Yggdrasil token; that Minecraft token is the value passed to the game. `PlayerProfiles.Read` and `PlayerProfiles.Select` conflict. See [LittleSkin Yggdrasil Connect](https://manual.littleskin.cn/feature/oauth-for-yggdrasil), [device flow](https://manual.littleskin.cn/advanced/oauth2/device-authorization-grant), and [API reference](https://manual.littleskin.cn/advanced/api).
- Ely.by has its own registered OAuth application flow and separately publishes an authlib-injector API. Its OAuth access token flow must not be treated as a generic Yggdrasil username/password flow. See [Ely.by authlib-injector](https://docs.ely.by/en/authlib-injector.html) and [Ely.by OAuth](https://docs.ely.by/en/oauth.html).
- HelloSkin publishes `https://helloskin.cn/api/yggdrasil` as its Yggdrasil API root. See [HelloSkin external login instructions](https://docs.helloskin.cn/yggdrasil/).

## Checklist

### Launch eligibility and identity

- [x] Allow a successfully authenticated Yggdrasil or UnifiedPass account to pass the pre-launch account gate.
- [x] Refresh the selected third-party account itself; do not substitute another Microsoft account as the player session.
- [x] Surface third-party authentication failures instead of silently falling back to Demo or offline identity.
- [x] Clear the correct UnifiedPass token after a hard refresh failure.
- [ ] Review Classic, NeoUI, CLI, and MCP launch entry points against the shared launch decision.

### Standard Yggdrasil protocol

- [x] Validate authenticate/refresh response shape and required access token, client token, and selected profile fields.
- [x] Keep profile binding on the protocol refresh operation and cover single/multiple-profile responses.
- [x] Separate configured OAuth client metadata from the Yggdrasil `clientToken`.
- [ ] Remove JWT-prefix heuristics; token representation does not identify the auth flow.
- [ ] Verify URL encoding, error classification, expiry handling, and token persistence.

### OAuth providers

- [x] PCL and XMCL default to LittleSkin password login via standard Yggdrasil. Explicit OAuth sends only the provider type.
- [ ] Verify both modes in the running launcher after the source review.

- [x] Implement LittleSkin Connect as its own device-code flow: OAuth device token -> profile list/selection -> Minecraft token creation -> shared Yggdrasil refresh/profile flow.
- [ ] Add per-provider client ID configuration and clear UI/API messaging for LittleSkin's app registration and allowlist requirement.
- [x] Keep Ely.by OAuth separate until its authorization-code redirect and client-secret requirements are met; retain its documented authlib-injector login preset.
- [ ] Validate cancellation, pending/slow_down/expiry, denied scopes, and refresh-token rotation.

### UnifiedPass

- [x] Share ID validation, registration URL and login payload between PCL and XMCL. Preserve username input and clear passwords on dialog dismissal or service changes.
- [ ] Exercise registration, invalid IDs, service switching and login retries in both running themes.

Observed [public space metadata](https://auth.mc-user.com:233/00000000000000000000000000000000/) on 2026-12-14. `meta.serverIP` was null. `apiRoot`, `jarVersion` and `jarHash` were top-level fields. This sample does not establish the full login protocol.

- [x] Fetch metadata using the 32-character server ID on each authentication flow; assign the returned `apiRoot` to the per-flow endpoint root.
- [x] Read only the documented `meta`, `apiRoot`, and `jarHash` values; clear absent optional metadata rather than retaining stale server state.
- [x] Validate an existing access token first; skip refresh after HTTP 204 and try refresh once on HTTP 403. HTTP 400, unexpected statuses and transport failures stop without token rotation.
- [x] Use the documented Mojang-compatible authenticate/refresh/validate payloads and require HTTP 204 for successful validation.
- [x] Carry optional `jarHash` into launch preparation and verify cached/downloaded JAR bytes when supplied.
- [x] Keep the entered username verbatim and omit the optional agent object rather than sending a false launcher identity.
- [x] Strip UnifiedPass password and login-name input from serialized account state, including failed/interrupted login paths.
- [x] Enforce the documented Java 8u101 minimum before installing/launching Nide8Auth.
- [x] Map Nide8Auth documented process status codes (unknown, invalid server ID, network error) to actionable launcher errors.
- [x] Configuration permits clearing the ID and expires the previous session. Login requires a specific server ID. Removed the custom discovery URL from account storage, API and NeoUI.
- [x] Reviewed the [official launcher developer documentation](https://login.mc-user.com:233/index/doc) on 2026-12-14; build, serial mock-flow validation, and real-account verification remain pending.

- [x] Schedule checks using the last successful in-process verification instead of the token issue time. Recheck on restart and after 12 hours. The resolved root is flow-local. Luna currently requires same-origin HTTPS for credential requests.
- [ ] Verify the multi-profile fallback separately. The documented response already contains a selected profile. Optional invalidate and signout are out of this pass.
- [x] Require successful non-empty auth/refresh tokens and structurally valid profiles before reporting account success.
- [x] Treat only HTTP 204 response as successful validation; never treat an unrelated 404 as valid.
- [ ] Exercise profile selection, refresh, error responses, and launch command session fields.

### Presets and verification

- [x] Add documented LittleSkin, HelloSkin, and Ely.by API roots; remove the localhost placeholder preset.
- [ ] Add remaining presets only when their owner publishes a stable endpoint and supported login protocol.
- [ ] Build through the repository Pixi profile and run account/auth tests serially.
- [ ] Run provider-independent mock HTTP integration scenarios; live account login remains a separate manual check.

### Authlib-injector API Location (ALI)
- [x] Resolve ordinary Yggdrasil input domains through HTTPS ALI discovery across Classic, NeoUI, CLI, and MCP.
- [x] Keep split auth/session roots independent, share one discovered root only when session URL is omitted or identical, and bound redirects/timeouts.
- [ ] Preserve explicit API paths and make failed discovery actionable without HTTP fallback.

Ordinary Yggdrasil discovery runs during sign-in. Refresh reuses the saved API roots. Managed-local and LittleSkin Connect use their own endpoints. Pending verification includes cross-origin ALI, malformed redirects, profile binding, and all frontends.

### Source review — 2026-12-14

- Classic, PCL, XMCL and CLI accept a blank session URL. API login normalizes domains and the shared AuthFlow performs ALI before ordinary sign-in. The preset function probe uses the same discovery step.
- Provider edits expire previous credentials while retaining the account identity for reauthentication. Both password providers bind selected profiles on refresh.
- Still open: live provider contracts, agent interactions, integration tests, and build validation.
