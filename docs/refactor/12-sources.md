# Reference checks

Use these sources to design tests. They do not establish that this product supports the referenced behavior. Check the version used by the actual fixture.

- [www.rfc-editor.org](https://www.rfc-editor.org/rfc/rfc9110.html#section-9.2.2) · Use method semantics and demonstrated idempotence to constrain automatic retries.
- [www.rfc-editor.org](https://www.rfc-editor.org/rfc/rfc6585#section-4) · Respect rate-limit responses and communicate the wait to callers.
- [html.spec.whatwg.org](https://html.spec.whatwg.org/multipage/server-sent-events.html) · Check UTF-8, line endings, comments and event dispatch with chunked fixtures. Provider-specific completion still needs its own explicit rule.

## Internal evidence

[`README.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/README.md) · [`docs/architecture.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/architecture.md) · [`docs/console-design.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/docs/console-design.md) · [`plans/261225-1343-goal-driven-rewrite/contract.md`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/plans/261225-1343-goal-driven-rewrite/contract.md) · [`config/settings.schema.json`](https://github.com/anylabvn/anydrip/blob/c652bfba31118d34f67a17be3cd729f1cec58ce9/config/settings.schema.json)

The structure follows [UnLab planning material](https://github.com/anylabvn/unlab/tree/feat/plugin-core/docs/refactor). The architecture and test boundaries here belong to this repository.
