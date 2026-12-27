# ADR 009: Single sign-on

## Decision

People can sign in to the web UI with OpenID Connect. SnapLLM uses the authorization code
flow with PKCE and a client secret, and keeps its own sessions. One provider can be set up.
Apps keep using API keys.

## Reasons

- **OpenID Connect only.** Google, Microsoft Entra, Okta and Keycloak all support it. SAML
  needs signed XML, which is hard to check safely.
- **The signature of the ID token is not checked.** SnapLLM gets the token directly from the
  provider over TLS, which OpenID Connect Core 3.1.3.7 accepts in its place. Issuer,
  audience, expiry and nonce are checked. Tokens from any other source are never accepted.
- **Only confirmed email addresses count.** Otherwise someone could enter a foreign address
  at the provider. For Google, a domain needs the `hd` claim, which only accounts managed by
  that company have.
- **Admin is never the default role.** It needs a rule for a group or an address.
- **People are known by issuer and subject,** not by email address, because addresses can be
  given to someone else.
- **Sessions in memory only, stored as hashes.** A copied folder contains no usable session.
  The price is that a restart signs everyone out.
- **A cookie instead of a token in the page,** so scripts cannot read it. It is `HttpOnly` and
  `SameSite=Strict`, and changes also need an allowed `Origin`.
- **The same limits, roles and usage as API keys.** One check decides for both.
- **A changed client ID or provider clears the secret,** so it is never sent to another one.

## Limits

- A role is only checked at sign-in. Blocking a person ends their sessions at once.
- Signing out does not end the session at the provider.
- The desktop app cannot use it, because its pages do not come from the server.
