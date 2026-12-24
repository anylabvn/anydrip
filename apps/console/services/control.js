export async function api(op, props = {}) {
  const r = await fetch("/control", {
    method: "POST",
    headers: { "X-AnyDrip": "1", "Content-Type": "application/json" },
    body: JSON.stringify({ ...props, op }),
  });
  const j = await r.json();
  if (!r.ok || j.error) throw Error(j.error?.message || j.error);
  return j;
}
