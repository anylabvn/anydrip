# Shared contract

9Router sits in the middle. Names are from its point of view.

    client -> INPUT RELAY -> 9ROUTER -> OUTPUT RELAY -> proxy -> upstream
              (gateway)                 (bridge + CONNECT)

Wrapping both ends. The input relay limits and holds before 9Router; the output relay holds, picks the
proxy and the identity, and only hands back a clean answer.

There is exactly one model. The app registers ONE provider in 9Router per fleet, pointed at the relay's
bridge (`/bridge/<fleetId>/v1`) with the fleet's own relay credential. No node, no connection and no combo
is created: 9Router simply forwards to the relay, which owns the member pool (each member = one proxy bound
to one identity), chooses the member for each request, holds until an upstream answers cleanly, and only
then answers 9Router. Members never appear in 9Router.

The relay is a transparent wrapper. 9Router resolves the model (for example `oc/deepseek-v4.1-flash-free`)
and hands the relay an ordinary request; the relay forwards method, path, body and protocol headers to the
fleet's `upstream.baseUrl`, adding only the selected member's identity headers, user agent and credential.
It contains no provider-specific knowledge, rewrites no model name and no body field, and passes fields such
as `reasoning_effort: high` through byte-identical. `oc` here is a fleet name — the fleet's provider name and
model prefix — never a special case in the code.

## 1. Settings schema (owner: core)
`config/settings.schema.json` is the only place for tunables, embedded at build:

    {"version":2,
     "groups":[{"id":"input.limits","area":"input","title":"...","description":"..."}],
     "settings":[{"key":"input.maxActive","group":"input.limits","type":"integer","default":8,
       "min":1,"max":128,"unit":"requests","label":"...","description":"...",
       "zero":"...","advanced":false,"restart":false,"legacy":"active"}]}

- `type`: integer | boolean | string | url | enum | set | map. Enum/set use `options:[{value,label,description}]`.
  Map uses `entry` with the same field shape. `zero` = what 0 means, required when min is 0.
- `restart`: gateway restart needed (listen/ports). `legacy`: old key, migrated on load of config and presets.
- Cross-field rules: `rules:[{"left","op":"<=","right","scale"?,"message"}]` in the same file.
- Areas and key prefixes: `input.*`, `router.*`, `output.*`, `proxy.*`, `fleet.*` (defaults for new
  fleets), `system.*`. Milliseconds end in `Ms`, seconds in `Sec`, sizes in `KiB`/`MiB`.
- Labels and descriptions: Vietnamese, plain words, written for an operator who has not read the code.
  Label = noun phrase, no abbreviation or code term. Description = what it does, then when to raise or
  lower it. Max two short sentences.
- Fixed facts stay in code as named constexpr with a reason: protocol limits, HTTP codes, crypto sizes.

C++ (`anydrip/core/settings.hpp`): immutable `Settings`, passed as `std::shared_ptr<const Settings>`.

    static Settings defaults(); static Settings from(const J& stored);   // migrates legacy, validates
    Settings with(const J& patch) const;                                 // throws SettingsError{key,message}
    int integer(std::string_view key) const; bool flag(...); std::string text(...); const J& json(...);
    const J& values() const; static const J& schema();

An unknown key throws. No fallback values at call sites. Components read a small typed struct once per
configure (`InputConfig`, `OutputConfig`, `SupplyConfig`, ...), each defined in its own component.

## 2. Admin API (owner: control-plane)
`POST /control` with header `X-AnyDrip: 1`, body `{op,...}`. Errors `{error,message,field?}`.

| op | request | result |
|---|---|---|
| schema | - | the schema document |
| settings | `{values}` patch, `{reset:[keys]}` | `{values}` |
| monitor | - | snapshot, section 4 |
| fleets | `{action:list}` | `{fleets:[Fleet + status]}` |
| fleets | `{action:save, fleet}`, `{action:remove,id}`, `{action:pause/resume,id}` | `{fleet}` |
| fleets | `{action:retry,id}` clears waits and errors | `{fleet}` |
| proxies | `{action:list,filter,sort,offset,limit}` | `{rows,total}` |
| proxies | `{action:add,text}`, `{action:check/allow/block/remove,ids}` | `{ok,count}` |
| sources | `{action:list/save/remove/fetch}` | sources with yield statistics |
| router | `{action:status/models/combos/providers}` | read-only 9Router view |
| events | `{filter:{level,area,trace,fleet,provider,proxy,text},before,limit}` | `{rows,next}` |
| trace | `{id}` | `{trace,spans:[...]}` |
| presets | `{action:list/save/apply/remove,name}` | |

## 3. Fleet = the goal (owner: control-plane)

    {"id","name","enabled",
     "count":5,
     "name":"...",  // provider name in 9Router and model prefix for clients
     "upstream":{"kind":"openai-compatible|anthropic-compatible","apiType":"chat|responses",
                 "baseUrl","keyEnv":"ANYDRIP_KEY_X or ANYDRIP_KEY_X_{n}, or empty when the service needs no credential","models":[]},
     "proxy":{"mode":"exclusive|sticky|round-robin|random|direct","protocols":[]},
     "identity":{"clientHeader","machineHeader","userAgent"},
     "recovery":{...overrides of fleet.* defaults}}

`name` is the fleet's provider name in 9Router and the model prefix clients use; there is no combo object in
9Router and no `combo.strategy` knob, ordering comes from `proxy.mode` and member health. The reconciler
provisions exactly one provider for the fleet: `name`, `baseUrl = <relay>/bridge/<fleetId>/v1`, key = the
fleet's relay credential (generated once, stored with the fleet, never logged), models = `upstream.models`.
Deleting the fleet deletes that provider and its credential.

Members are created by the app: name, stable client id and machine id, bound proxy, own upstream credential.
Changing `count` adds or removes members and keeps the others untouched. Members live only in fleet state and
are never registered in 9Router; only the fleet's single provider is.

Reconciler: one loop, observe -> plan -> act, idempotent, bounded backoff, survives restart. Needs:
supply proxies -> bind -> provision the fleet provider -> verify members. It runs on change, on relevant
events and on an interval.
Status: `{phase: "paused|supplying|provisioning|ready|degraded|blocked", ready, desired,
reason:{code,message,action?}, nextAttemptAt, provider:{name,baseUrl,registered},
members:[{id,name,clientId,machineId,proxy,state,reason,lastOkAt,requests,failures,p95Ms}]}`.

Proxy supply: demand = sum of fleet needs + `proxy.reserve`. When usable < demand, fetch sources, check
candidates at the configured concurrency, admit by policy. When satisfied, only keep the pool fresh.
`proxy.admission`: `manual` | `trusted-sources` (default; the source has `trusted:true`) | `any-passing`.
A user block always wins. Never fall back to a direct connection unless mode is `direct`.

Address rule for lists: entries with a loopback, private or reserved address are dropped. Exception: a
source with `trusted:true` whose own URL host is a literal loopback IP may supply loopback proxies. Host
names never qualify, redirects are not followed, private ranges stay excluded. Adding by hand is unchanged.

### Member lifecycle: create, keep, replace
A member is one unit: client id + machine id + proxy + that member's upstream credential. Its identity is
generated once at creation and never edited or rotated. A broken member is retired and replaced whole.

The member list is a pool exactly like the proxy pool: a member that leaves rotation is replaced by a new one
appended to the list, and the pool of members offered to a request is rebuilt from the members currently in
rotation. Nothing waits for the replacement: a member that is retiring, refused or still being provisioned is
simply not offered, and the request is carried by another member. `count` is the target of the pool, not the
number of live slots; the fleet reports it as `ready/desired`.

- Replace when the member is technically broken: its proxy is dead or lost eligibility, or the proxy fails
  early (connect, first byte, reset) `fleet.replaceAfterFailures` times within the window.
- Replacement: take a usable proxy, create the new member with its own new identity and credential, verify it
  through its own proxy, put it into the pool, then drop the old one. The old member leaves rotation at once,
  so other members carry its traffic while this runs. No usable proxy: the old member leaves rotation and the
  fleet reports `supplying`.
- `fleet.onFailure`: `replace` (default) | `rebind-proxy` (keep the member, change only its proxy) | `stop`.
- `fleet.onRefusal`: `wait` (default) | `replace`. A member refused upstream (401/403/429) is never breakage.
  With `wait` it keeps its identity, its proxy and its wait (401/403 until the user retries, 429 for
  max(configured, Retry-After)) and is never replaced or rebound. With `replace` the refused member is retired
  and replaced whole by a successor with its own identity and its own proxy, still bounded by
  `fleet.maxReplacementsPerHour` and `fleet.maxProbeAttemptsPerHour`; a 429 wait still has to elapse before the
  successor serves traffic.
- Loop guard (`onRefusal=replace` only): a successor refused with the same `reasonCode` as the member it
  replaced, twice in a row within the hour, is not a member fault. The fleet then stops there, keeps serving
  on the members that still work, and reports phase `blocked` with `reason.code` `auth` or `rate_limit` and
  `nextAttemptAt` null so the operator acts on the key or the account. `fleets action:retry` clears it.
- `maxReplacementsPerHour` bounds all replacement for the fleet.
- A shared outage is not breakage. When every active member breaks in the same window, nothing is replaced:
  the app calls `proxy.checkUrl` directly (one plain call through that address, no proxy, no fleet traffic, no
  quota). A reachable address means the AI service is down; an unreachable one is inconclusive and gives no
  proxy verdict either. Until a proxy is proven dead by that direct call, or by a spare that passed a check
  since, the members stay `upstreamDown` and the fleet reports `outage`.
- A member that is refused or waiting inherits its wait; a successor created from a 429 never serves before
  that wait elapses.
- A late result never changes a refusal: a 5xx arriving during a 429 wait keeps the cause, the wait and the
  freeze, and does not count toward `fleet.replaceAfterFailures`; a 401/403 or 429 resets that count.
- Member status adds `reasonCode` (`rate_limit | auth | errors | proxy | resource | supply | provisioning |
  outage | limit`, empty when fine), `nextAttemptAt` (null when the user has to act), `action`, `createdAt`, `replaces`; fleet status adds `replacements:[{at,oldId,newId,reason}]`.

## 4. Monitor snapshot (data-plane supplies input/router/output, control-plane the rest)
    {"at","startedAt","uptimeMs","process":{cpu,ramMiB},
     "input":{active,queued,oldestQueuedMs,limits,rate:{rps,rpm},totals:{received,ok,failed,rejected,retried},
              latency:{...},errors:[{code,count,lastAt}],requests:[...]},
     "router":{reachable,authenticated,version,active,totals,latency,errors,circuits:[...]},
     "output":{http:{active,totals,latency,errors},
               tunnel:{active,limit,totals,setup:{...},warm:{ready,pending,target},routes:[...],errors}},
     "supply":{total,usable,demand,reserve,deficit,checking,byState,byProtocol,bySource,rates},
     "fleets":[status summary], "problems":[{severity,area,message,action,since}],
     "series":{"stepSec","points":[{t,inRps,outRps,active,queued,errors,p95Ms,usable}]}}

latency = `{count,avgMs,p50Ms,p95Ms,p99Ms,maxMs}`, null when there is no sample. Counters are never
summed across hops. `series` is kept by the server with length set in the schema.

## 5. Trace
Trace id = input request id, forwarded to 9Router as a header. A span is `{trace,hop:"input|router|output|
tunnel",name,at,ms,status,error,fleet,provider,proxy,attempt}`. If 9Router drops the header, correlation
on the output side is marked `"match":"inferred"` only with a single possible candidate, otherwise the
span stays unlinked. Never guess. No bodies, credentials or identity values in events.

## 6. Holding a request inside the relays (owner: data-plane)
The relay is the only place that absorbs a failure. A client never sees a transient fault of our own
plumbing, and 9Router never has to understand one: no 502/503/504 and no connection reset is produced by
the input relay while the request still has budget and a usable route exists, and the output relay never
answers 9Router with a proxy artifact while another route could carry the same request.

- Input relay holds: a request waits in the queue while `input.maxActive`, the rate windows or a provider
  circuit are busy, with `input.queueWaitMs` as the wait for a first attempt and `input.deadlineMs` as the
  hard stop. A transient failure of the router hop is retried inside the same job via `router.retries`,
  `router.retryDelayMs` and `router.retryPerMinute`; the client sees one response, not the attempts.
- Output relay holds: a proxy that fails to connect, resets, stalls or dies mid-body is replaced inside the
  same exchange from the route pool up to `output.maxAttempts` within `output.setupBudgetMs` per route; a
  request that already reached the provider and broke after headers is retried only when nothing was sent to
  the client. 9Router sees one CONNECT, not the attempts.
- What still reaches the client is only final: a real upstream answer (including 401/403/429/5xx, which are
  the provider's words, not ours), `deadline` (504), cancellation (499), or a genuine exhaustion where every
  option was tried — and then the body carries `error.type` plus the last `reasonCode` and the trace id.
- Order of preference when the budget runs out: serve from any member, then wait, then a clear refusal with
  the reason and a `Retry-After` when the app knows it. Never a bare 502 from an internal step.
- Every absorbed failure is counted where it happened (`input.errors`, `output.http.errors`,
  `output.tunnel.errors`) with its `reasonCode`, so the monitor shows "we held it" rather than the client
  seeing it. `problems[]` reports a held condition once per episode, not per request.

### Output relay as the pool
The bridge request carries no member in its path: `/bridge/<fleetId>/v1/<path>`. The relay picks the member
for that request — a proxy bound to one identity (client id + machine id headers + user agent) — and owns
everything after it:

- Pick an eligible member (proxy retained, healthy, within its limits). Try it; on connect failure, reset, a
  body that breaks before anything reached the client, or a proxy timeout, cut it early and try the next
  member inside the same request, up to `output.candidatesPerRequest` and within `output.setupBudgetMs` per attempt.
- Early cut: a proxy that has not answered its CONNECT within `output.connectMs`, or whose first byte has
  not arrived before the request's own timeout, is abandoned, its route retired and the request continues
  elsewhere. Its outcome is recorded against the member, never against the client or 9Router.
- A refusal (401/403/429) from a completed exchange is the member's verdict, not a proxy failure: while no
  byte has reached 9Router, the relay records it against that member and tries the next candidate, up to
  `output.candidatesPerRequest`. Only when every candidate is refused does 9Router get the last refusal's
  status, body and `Retry-After` verbatim.
- Identity is applied per member, always: `identity.clientHeader: <clientId>`, `identity.machineHeader:
  <machineId>`, `userAgent`, plus the upstream credential for that member. A request is one member from
  start to finish; no header is ever mixed from two members, and no member's identity is reused after it is
  retired.
- Only a clean answer is handed to 9Router: a 2xx, or a genuine upstream refusal (4xx/5xx) that the provider
  itself produced after a completed exchange. Anything the relay could still absorb — proxy dead, tunnel
  cut, empty body, truncated stream, gateway's own transport error — is retried on another member first.
- The member pool a request may use comes from fleet state each pass: active, verified, proxy retained,
  healthy, not frozen, not in cooldown. A member that leaves rotation is not offered again.
- When every member has been tried and none produced a clean answer, the relay answers 9Router with one
  structured failure (`error.type`, `reasonCode`, `trace`) so the input relay can hold and retry there
  instead of letting it become a client error. If the request already streamed anything to the client, the
  relay aborts the stream rather than finishing it as if it were complete.
- Members are retired and replaced whole (new identity + new proxy) as section 3 says; a member leaving
  rotation is never picked again, and the request in flight on it is rerouted.

## 7. Work rules
- Edit only files you own. For a change elsewhere, message the owner or report it.
- One responsibility per file, target under 300 lines. No commented-out or unused code.
- Own build directory: `out/work-<agent>`. Do not touch `state/`, other build directories, or a process
  you did not start. Port 20128-20131 are taken; tests bind port 0 or an own range.
- No commits. Do not create markdown outside `plans/`.
