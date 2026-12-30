# ADR 020: The login provider reports who has left (SCIM)

## Decision

SnapLLM has the user endpoints of SCIM 2.0. Accounts that are reported there give nobody access. If an account is
deactivated or deleted, the person who belongs to it loses sessions, personal keys and batches at once.

## Reasons

- **It only takes access away.** Who may sign in is decided in one place, the settings of single sign-on. With a second place,
  a leaked token could make an admin.
- **A token of its own,** which works nowhere else. The provider keeps it for years, so it must not be an admin key. Only its
  hash is stored.
- **Permanent ids before names.** Microsoft Entra has a different `sub` for each application, so its `oid` is compared as well. User names
  and email addresses can change or go to somebody else, and are only used to find a person for the first time.
- **The connection between a person and an account stays.** Providers rename deleted accounts. If names were compared each time, a
  renamed account would no longer fit, and the person would have access again.
- **Only confirmed email addresses count,** and user names come first. A person who is connected with the wrong account would keep
  access when their own one is deactivated.
- **Only a sign-in gives access back.** After somebody has lost access, neither an active account nor a new one with the same name
  is enough. Otherwise the token could revive a personal key, or a person who left could profit from a new account with
  their old address.
- **A restored backup needs new sign-ins,** since nobody knows who has left since then.
- **Leaving out `active` changes nothing.** A new account is active, but an incomplete update does not give access back.
- **Unknown fields are accepted and forgotten.** Providers send titles and phone numbers, and stop at an error. SnapLLM does not keep them.
- **No groups.** Roles come from the groups at the sign-in. Two sources could contradict each other.
- **After an account was deleted, a sign-in decides,** too. The provider refuses it for a real deletion. If somebody only removed the
  person from provisioning by mistake, nothing has to be repaired in SnapLLM.
- **A new version of the settings file,** only while SCIM is on. Earlier programs would ignore deactivated accounts.

## Limits

- Named API keys belong to no person and keep working.
- How soon it works depends on the provider. Entra sends changes at intervals.
- Each change writes the whole file. With thousands of accounts, the first transfer takes longer.
- Tested with the documented requests of Okta and Entra, not with real accounts.
