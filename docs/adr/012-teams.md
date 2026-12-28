# ADR 012: Teams

## Decision

API keys and people can belong to one team. A team has the same limits as a key, for all members
together. A request needs room in the limits of the key and of the team.

## Reasons

- **One level, one team for each key.** That covers departments and projects, and an admin can
  see at a glance which limits count. Organisations with several levels can use more servers.
- **Limits of teams only take away.** A key never gets more rights through its team. So a mistake
  in a team can block somebody, but not open anything.
- **Usage is stored with the team that spent it.** Adding up today's members would refill a
  budget when a key is deleted or moved.
- **Teams are in the same file as the keys.** A backup or a copy then never has keys without the
  limits of their teams.
- **A missing team blocks.** Its limits are not known then. The same goes for earlier versions of
  SnapLLM: they refuse files with teams.
- **No team admins.** Whoever can change the limits of a team can spend money. The four roles
  stay as they are, see ADR 008.
- **Members see totals only.** They need the reason for a refusal, not what others did.

## Limits

- Token limits can be exceeded by requests that run at the same time, as with keys. Budgets for
  cloud models cover this, because the highest expected cost is set aside before a chat starts.
  It is estimated from the length of the text, so a very unusual text can cost a little more.
- Operators can load a local model under any name, so a list of models does not bind them there.
- Names of teams appear in the metrics. Only admins choose them, and there are at most 200.
