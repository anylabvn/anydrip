# Shared contract

9Router sits in the middle. Names are from its point of view.

    client -> INPUT RELAY -> 9ROUTER -> OUTPUT RELAY -> proxy -> upstream
              (gateway)                 (bridge + CONNECT)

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
     "combo":{"name","strategy":"fallback|round-robin"},
     "upstream":{"kind":"openai-compatible|anthropic-compatible","apiType":"chat|responses",
                 "baseUrl","keyEnv":"ANYDRIP_KEY_X or ANYDRIP_KEY_X_{n}","models":[]},
     "proxy":{"mode":"exclusive|sticky|round-robin|random|direct","protocols":[]},
     "identity":{"clientHeader","machineHeader","userAgent"},
     "recovery":{...overrides of fleet.* defaults}}

Members are created by the app: name, stable client id and machine id, bound proxy, 9Router node,
connection, combo membership. Changing `count` adds or removes members and keeps the others untouched.

Reconciler: one loop, observe -> plan -> act, idempotent, bounded backoff, survives restart. Needs:
supply proxies -> bind -> provision -> verify. It runs on change, on relevant events and on an interval.
Status: `{phase: "paused|supplying|provisioning|ready|degraded|blocked", ready, desired,
reason:{code,message,action?}, nextAttemptAt, members:[{id,name,clientId,machineId,proxy,state,reason,
connectionId,lastOkAt,requests,failures,p95Ms}]}`.

Proxy supply: demand = sum of fleet needs + `proxy.reserve`. When usable < demand, fetch sources, check
candidates at the configured concurrency, admit by policy. When satisfied, only keep the pool fresh.
`proxy.admission`: `manual` | `trusted-sources` (default; the source has `trusted:true`) | `any-passing`.
A user block always wins. Never fall back to a direct connection unless mode is `direct`.

Address rule for lists: entries with a loopback, private or reserved address are dropped. Exception: a
source with `trusted:true` whose own URL host is a literal loopback IP may supply loopback proxies. Host
names never qualify, redirects are not followed, private ranges stay excluded. Adding by hand is unchanged.

### Member lifecycle: create, keep, replace
A member is one unit: client id + machine id + proxy + 9Router node/connection + combo entry. Its identity
is generated once at creation and never edited or rotated. A broken member is retired and replaced whole.

- Replace when the member is technically broken: its proxy is dead or lost eligibility, or its own node or
  connection cannot be repaired, or connection failures/timeouts/5xx reach `fleet.replaceAfterFailures`.
- Replacement: take a usable proxy, create the new member with its own new identity, provision and verify it,
  swap it into the combo at the same position, then remove the old node and connection. No usable proxy:
  the old member leaves rotation and the fleet reports `supplying`.
- `fleet.onFailure`: `replace` (default) | `rebind-proxy` (keep the member, change only its proxy) | `stop`.
- If the same failure hits all members at once, the upstream is down: back off, do not replace. Limit
  replacements with `fleet.maxReplacementsPerHour`.
- Upstream answers 401/403/429 are not breakage. 401/403: stop until the user retries. 429: wait
  max(configured, Retry-After). Such a member still counts toward `count`, is never replaced or rebound while
  in that state, and a proxy failure during the wait does not shorten it: a replacement inherits the wait.
- A member refused upstream is not rotated: the fleet keeps the identity it has and stops (401/403) or waits
  (429). A member broken for its own reasons (proxy dead, connect/TLS/timeout/5xx reaching
  `fleet.replaceAfterFailures`) is replaced whole with a new identity, as above.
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

## 6. Work rules
- Edit only files you own. For a change elsewhere, message the owner or report it.
- One responsibility per file, target under 300 lines. No commented-out or unused code.
- Own build directory: `out/work-<agent>`. Do not touch `state/`, other build directories, or a process
  you did not start. Port 20128-20131 are taken; tests bind port 0 or an own range.
- No commits. Do not create markdown outside `plans/`.
