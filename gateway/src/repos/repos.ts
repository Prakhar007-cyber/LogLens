import { randomUUID } from "node:crypto";

import type { Db } from "../db/db.js";

// Thin data-access functions. SQL lives here and nowhere else; routes deal
// in plain objects. Every project-scoped query filters by project_id so a
// bug in a route cannot leak another tenant's rows.

export interface User {
  id: string;
  email: string;
  name: string;
  password_hash: string;
  created_at: Date;
}

export interface Project {
  id: string;
  name: string;
  created_by: string;
  created_at: Date;
  role?: string;
}

export interface ApiKey {
  id: string;
  project_id: string;
  name: string;
  prefix: string;
  created_at: Date;
  last_used_at: Date | null;
  revoked_at: Date | null;
}

export interface SavedQuery {
  id: string;
  project_id: string;
  user_id: string;
  name: string;
  query: string;
  created_at: Date;
  updated_at: Date;
}

export type Comparator = ">" | ">=" | "<" | "<=";

export interface AlertRule {
  id: string;
  project_id: string;
  name: string;
  query: string;
  window_seconds: number;
  comparator: Comparator;
  threshold: number;
  enabled: boolean;
  webhook_url: string | null;
  state: "ok" | "firing";
  last_value: number | null;
  last_evaluated_at: Date | null;
  created_at: Date;
  updated_at: Date;
}

export interface AlertEvent {
  id: string;
  rule_id: string;
  state: "ok" | "firing";
  value: number;
  created_at: Date;
}

export function createRepos(db: Db) {
  return {
    users: {
      async create(email: string, name: string, passwordHash: string): Promise<User> {
        const { rows } = await db.query<User>(
          "INSERT INTO users (id, email, name, password_hash) VALUES ($1, $2, $3, $4) RETURNING *",
          [randomUUID(), email, name, passwordHash],
        );
        return rows[0]!;
      },
      async byEmail(email: string): Promise<User | undefined> {
        return (await db.query<User>("SELECT * FROM users WHERE email = $1", [email])).rows[0];
      },
      async byId(id: string): Promise<User | undefined> {
        return (await db.query<User>("SELECT * FROM users WHERE id = $1", [id])).rows[0];
      },
    },

    projects: {
      async create(name: string, userId: string): Promise<Project> {
        const id = randomUUID();
        const { rows } = await db.query<Project>(
          "INSERT INTO projects (id, name, created_by) VALUES ($1, $2, $3) RETURNING *",
          [id, name, userId],
        );
        await db.query("INSERT INTO project_members (project_id, user_id, role) VALUES ($1, $2, 'owner')", [
          id,
          userId,
        ]);
        return { ...rows[0]!, role: "owner" };
      },
      async listForUser(userId: string): Promise<Project[]> {
        return (
          await db.query<Project>(
            `SELECT p.*, m.role FROM projects p
               JOIN project_members m ON m.project_id = p.id
              WHERE m.user_id = $1
              ORDER BY p.created_at ASC`,
            [userId],
          )
        ).rows;
      },
      async forMember(projectId: string, userId: string): Promise<Project | undefined> {
        return (
          await db.query<Project>(
            `SELECT p.*, m.role FROM projects p
               JOIN project_members m ON m.project_id = p.id
              WHERE p.id = $1 AND m.user_id = $2`,
            [projectId, userId],
          )
        ).rows[0];
      },
    },

    apiKeys: {
      async create(projectId: string, name: string, prefix: string, keyHash: string): Promise<ApiKey> {
        const { rows } = await db.query<ApiKey>(
          `INSERT INTO api_keys (id, project_id, name, prefix, key_hash) VALUES ($1, $2, $3, $4, $5)
           RETURNING id, project_id, name, prefix, created_at, last_used_at, revoked_at`,
          [randomUUID(), projectId, name, prefix, keyHash],
        );
        return rows[0]!;
      },
      async list(projectId: string): Promise<ApiKey[]> {
        return (
          await db.query<ApiKey>(
            `SELECT id, project_id, name, prefix, created_at, last_used_at, revoked_at
               FROM api_keys WHERE project_id = $1 ORDER BY created_at DESC`,
            [projectId],
          )
        ).rows;
      },
      async revoke(projectId: string, id: string): Promise<boolean> {
        const { rows } = await db.query<{ id: string }>(
          "UPDATE api_keys SET revoked_at = now() WHERE id = $1 AND project_id = $2 AND revoked_at IS NULL RETURNING id",
          [id, projectId],
        );
        return rows.length > 0;
      },
      async findActiveByHash(keyHash: string): Promise<{ id: string; project_id: string } | undefined> {
        return (
          await db.query<{ id: string; project_id: string }>(
            "SELECT id, project_id FROM api_keys WHERE key_hash = $1 AND revoked_at IS NULL",
            [keyHash],
          )
        ).rows[0];
      },
      async touch(id: string): Promise<void> {
        await db.query("UPDATE api_keys SET last_used_at = now() WHERE id = $1", [id]);
      },
    },

    savedQueries: {
      async list(projectId: string): Promise<SavedQuery[]> {
        return (
          await db.query<SavedQuery>("SELECT * FROM saved_queries WHERE project_id = $1 ORDER BY name ASC", [
            projectId,
          ])
        ).rows;
      },
      async create(projectId: string, userId: string, name: string, query: string): Promise<SavedQuery> {
        const { rows } = await db.query<SavedQuery>(
          "INSERT INTO saved_queries (id, project_id, user_id, name, query) VALUES ($1, $2, $3, $4, $5) RETURNING *",
          [randomUUID(), projectId, userId, name, query],
        );
        return rows[0]!;
      },
      async update(projectId: string, id: string, name: string, query: string): Promise<SavedQuery | undefined> {
        return (
          await db.query<SavedQuery>(
            `UPDATE saved_queries SET name = $3, query = $4, updated_at = now()
              WHERE id = $1 AND project_id = $2 RETURNING *`,
            [id, projectId, name, query],
          )
        ).rows[0];
      },
      async remove(projectId: string, id: string): Promise<boolean> {
        return (
          (await db.query("DELETE FROM saved_queries WHERE id = $1 AND project_id = $2 RETURNING id", [id, projectId]))
            .rows.length > 0
        );
      },
    },

    alerts: {
      async list(projectId: string): Promise<AlertRule[]> {
        return (
          await db.query<AlertRule>("SELECT * FROM alert_rules WHERE project_id = $1 ORDER BY created_at ASC", [
            projectId,
          ])
        ).rows;
      },
      async get(projectId: string, id: string): Promise<AlertRule | undefined> {
        return (
          await db.query<AlertRule>("SELECT * FROM alert_rules WHERE id = $1 AND project_id = $2", [id, projectId])
        ).rows[0];
      },
      async create(projectId: string, r: AlertRuleInput): Promise<AlertRule> {
        const { rows } = await db.query<AlertRule>(
          `INSERT INTO alert_rules (id, project_id, name, query, window_seconds, comparator, threshold, enabled, webhook_url)
           VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9) RETURNING *`,
          [
            randomUUID(),
            projectId,
            r.name,
            r.query,
            r.window_seconds,
            r.comparator,
            r.threshold,
            r.enabled,
            r.webhook_url ?? null,
          ],
        );
        return rows[0]!;
      },
      async update(projectId: string, id: string, r: AlertRuleInput): Promise<AlertRule | undefined> {
        return (
          await db.query<AlertRule>(
            `UPDATE alert_rules SET name = $3, query = $4, window_seconds = $5, comparator = $6,
                    threshold = $7, enabled = $8, webhook_url = $9, updated_at = now()
              WHERE id = $1 AND project_id = $2 RETURNING *`,
            [
              id,
              projectId,
              r.name,
              r.query,
              r.window_seconds,
              r.comparator,
              r.threshold,
              r.enabled,
              r.webhook_url ?? null,
            ],
          )
        ).rows[0];
      },
      async remove(projectId: string, id: string): Promise<boolean> {
        return (
          (await db.query("DELETE FROM alert_rules WHERE id = $1 AND project_id = $2 RETURNING id", [id, projectId]))
            .rows.length > 0
        );
      },
      async listEnabled(): Promise<AlertRule[]> {
        return (await db.query<AlertRule>("SELECT * FROM alert_rules WHERE enabled = true")).rows;
      },
      async recordEvaluation(id: string, state: "ok" | "firing", value: number): Promise<void> {
        await db.query(
          "UPDATE alert_rules SET state = $2, last_value = $3, last_evaluated_at = now() WHERE id = $1",
          [id, state, value],
        );
      },
      async addEvent(ruleId: string, state: "ok" | "firing", value: number): Promise<AlertEvent> {
        const { rows } = await db.query<AlertEvent>(
          "INSERT INTO alert_events (id, rule_id, state, value) VALUES ($1, $2, $3, $4) RETURNING *",
          [randomUUID(), ruleId, state, value],
        );
        return rows[0]!;
      },
      async events(projectId: string, ruleId: string, limit = 50): Promise<AlertEvent[]> {
        return (
          await db.query<AlertEvent>(
            `SELECT e.* FROM alert_events e JOIN alert_rules r ON r.id = e.rule_id
              WHERE e.rule_id = $1 AND r.project_id = $2
              ORDER BY e.created_at DESC LIMIT $3`,
            [ruleId, projectId, limit],
          )
        ).rows;
      },
    },
  };
}

export interface AlertRuleInput {
  name: string;
  query: string;
  window_seconds: number;
  comparator: Comparator;
  threshold: number;
  enabled: boolean;
  webhook_url?: string | null;
}

export type Repos = ReturnType<typeof createRepos>;
