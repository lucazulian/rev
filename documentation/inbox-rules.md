# Inbox groups and rules

The inbox is divided into groups. Each item is in exactly one. Rules decide which.

## Using it

Open Settings > Inbox.

### Groups

A new installation has two groups:

| Group | Rule | Notify | Count |
| --- | --- | --- | --- |
| Requires me | New activity → Ping: Mention, Review request or Team | on | on |
| Everything else | none: it is the fallback | off | on |

Each group has a name and two switches:

| Switch | What it does |
| --- | --- |
| Notify | A system notification when new activity arrives in this group, while Rev is in the background |
| Count | The group's items count in the badge of the Inbox tab (and of the Dock icon) |

**Add group** adds one above the fallback. **Move up** changes the order, **Delete** removes a
group; its items fall to whichever group matches next. The last group has no rules and cannot
be deleted: it takes everything that matched nothing.

### Rules

A group has one or more rules (**Add rule**). An item belongs to the first group, from the top,
that has a rule matching it. So put specific groups above broad ones.

A rule matches when all of its conditions match. A condition left empty matches everything. A
condition with several values matches when any one of them does.

| Condition | Matches when |
| --- | --- |
| Repository | The item's repository is one of the list: `owner/repo`, or `owner/*` for all of an owner's, separated by commas |
| Author | The item was opened by one of these logins, separated by commas |
| Type | Any, Pull requests, or Issues |
| Item → Ping | Anywhere in the item's activity, you were mentioned, your review was requested, or a team of yours was pinged (the ones ticked) |
| New activity → Ping | The same, but only counting what happened since you last marked the item Done |

The difference between the last two: a pull request where you were mentioned last week and
which you marked Done matches Item → Ping for ever; it matches New activity → Ping only if the
activity that brought it back mentions you again.

### Examples

Only what asks for you, loudly; the rest quietly:

| Group | Rule |
| --- | --- |
| Requires me (Notify on) | New activity → Ping: Mention, Review request, Team |
| Everything else (Notify off) | |

One repository apart, bots out of the way:

| Group | Rule |
| --- | --- |
| Bots | Author: `dependabot[bot], renovate[bot]` |
| My project | Repository: `acme/widgets` |
| Requires me | New activity → Ping: Mention, Review request |
| Everything else | |

Bots is first so that a dependabot pull request in `acme/widgets` goes there and not to My
project.

## Limits

- At most 12 groups and 8 rules per group.
- No condition on labels, on the title, on draft state or on who was asked to review besides
  you.
- No "not": to leave something out of a group, catch it in a group above.
- Groups cannot be collapsed in the inbox.
