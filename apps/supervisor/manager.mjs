// Loopback endpoint through which the gateway forwards runtime commands from the console.
import { createServer } from "node:http";
import { once } from "node:events";
import { loopback } from "./network.mjs";

const bodyLimit = 16384;

export async function listen(key, act) {
  const server = createServer(async (req, res) => {
    if (req.method !== "POST" || req.url !== "/" + key) {
      res.writeHead(404).end();
      return;
    }
    try {
      let body = "";
      for await (const chunk of req) {
        body += chunk;
        if (body.length > bodyLimit) throw Error("Too large");
      }
      res.end(JSON.stringify(await act(JSON.parse(body))));
    } catch (e) {
      res.end(JSON.stringify({ error: e.message.slice(0, 150) }));
    }
  });
  server.listen(0, loopback);
  await once(server, "listening");
  return {
    url: `http://${loopback}:${server.address().port}/${key}`,
    close: () => server.close(),
  };
}
