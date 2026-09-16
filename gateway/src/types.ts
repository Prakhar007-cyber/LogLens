import type { Logger } from "pino";

import type { Config } from "./config.js";
import type { Db } from "./db/db.js";
import type { EngineClient } from "./engine/client.js";
import type { KvStore } from "./kv/store.js";
import type { Metrics } from "./metrics.js";
import type { Repos } from "./repos/repos.js";

/** Everything the HTTP layer needs, injected so tests can swap pieces. */
export interface Deps {
  config: Config;
  db: Db;
  repos: Repos;
  engine: EngineClient;
  kv: KvStore;
  metrics: Metrics;
  log: Logger;
}
