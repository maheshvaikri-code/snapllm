# ADR 019: Personal API keys

## Decision

People who sign in with single sign-on can make their own API keys, if an admin allows it. Such a key stands for the person:
it has the limits, team, budget and usage of the person. It only uses models, and works for a chosen number of days after
the last sign-in.

## Reasons

- **The person, not the key, has limits.** With limits for each key, everybody could make ten keys and get ten times as much.
- **Only the role user, also for admins.** Keys end up in editors, scripts and repositories. A leaked one should not
  change the server or read the audit log. Admins can still make a named key with more rights, on purpose.
- **Tied to the last sign-in.** SnapLLM hears from the provider only when somebody signs in. Without a sign-in, it cannot know
  whether the person still belongs to the company. The key would otherwise work for ever.
- **New rules need a new sign-in.** Groups are not stored, so SnapLLM cannot check the new rules for people who are not there.
  Changes that do not decide who may sign in, such as limits or the length of a session, do not stop the keys.
- **A refused sign-in counts as well.** If the provider confirms who somebody is, but the rules no longer let them in, their keys
  and sessions stop at once.
- **Batches remember the key,** not only the person. Otherwise a leaked key could leave work behind that goes on for days
  after the key was deleted.
- **A session is needed to change keys.** Otherwise a leaked key could make more keys, or replace itself.
- **Admins cannot renew them,** since the reply has the secret, and the admin could act in the name of the person.
- **Off by default.** It gives people access that lasts longer than their session, which an admin should decide.
- **Deleted completely.** Usage belongs to the person, so no record is needed to name it. Named keys stay in the file for that.
- **A new version of the key file,** only while there are personal keys. Earlier programs would ignore the owner, and the
  keys would work without limits and after a block.

## Limits

- Somebody who has lost their account at the provider keeps their keys for up to the chosen number of days, unless they are
  blocked in SnapLLM or the provider reports it with SCIM (ADR 020).
- There is no separate limit for one personal key, and usage is not shown for each of them.
- 10 keys for each person and 10,000 in all.
