import type { AlertRule, Comparator } from "../repos/repos.js";
import type { Deps } from "../types.js";

export function compare(value: number, comparator: Comparator, threshold: number): boolean {
  switch (comparator) {
    case ">":
      return value > threshold;
    case ">=":
      return value >= threshold;
    case "<":
      return value < threshold;
    case "<=":
      return value <= threshold;
  }
}

export interface EvaluationResult {
  ruleId: string;
  value: number;
  state: "ok" | "firing";
  changed: boolean;
}

/**
 * Evaluates every enabled alert rule on a fixed interval.
 *
 * A rule is "count of lines matching `query` in the last `window_seconds`
 * <comparator> threshold". Only state *transitions* (ok->firing,
 * firing->ok) create an event and call the webhook, so a rule that stays
 * firing does not spam.
 *
 * With several gateway replicas, each tick first takes a Redis lock
 * (SET NX PX) so exactly one replica evaluates per interval.
 */
export class AlertScheduler {
  private timer: NodeJS.Timeout | undefined;
  private running = false;

  constructor(
    private readonly deps: Deps,
    private readonly fetchImpl: typeof fetch = fetch,
  ) {}

  start() {
    const tick = async () => {
      try {
        const got = await this.deps.kv.setIfAbsent(
          "alerts:lock",
          String(process.pid),
          Math.max(1000, this.deps.config.ALERT_INTERVAL_MS - 500),
        );
        if (got) await this.runOnce();
      } catch (err) {
        this.deps.log.warn({ err }, "alert tick failed");
      }
      this.timer = setTimeout(tick, this.deps.config.ALERT_INTERVAL_MS);
    };
    this.timer = setTimeout(tick, 1000);
  }

  stop() {
    clearTimeout(this.timer);
  }

  async runOnce(now = Date.now()): Promise<EvaluationResult[]> {
    if (this.running) return []; // previous tick still going; skip
    this.running = true;
    try {
      const rules = await this.deps.repos.alerts.listEnabled();
      const results: EvaluationResult[] = [];
      for (const rule of rules) {
        try {
          results.push(await this.evaluate(rule, now));
          this.deps.metrics.alertEvaluations.inc({ outcome: "ok" });
        } catch (err) {
          this.deps.metrics.alertEvaluations.inc({ outcome: "error" });
          this.deps.log.warn({ err, ruleId: rule.id }, "alert evaluation failed");
        }
      }
      return results;
    } finally {
      this.running = false;
    }
  }

  private async evaluate(rule: AlertRule, now: number): Promise<EvaluationResult> {
    const res = await this.deps.engine.search({
      q: rule.query,
      project: rule.project_id,
      from: now - rule.window_seconds * 1000,
      to: now,
      limit: 0,
    });
    const value = res.total;
    const state = compare(value, rule.comparator, rule.threshold) ? "firing" : "ok";
    const changed = state !== rule.state;
    await this.deps.repos.alerts.recordEvaluation(rule.id, state, value);
    if (changed) {
      await this.deps.repos.alerts.addEvent(rule.id, state, value);
      if (rule.webhook_url) await this.notify(rule, state, value, now);
    }
    return { ruleId: rule.id, value, state, changed };
  }

  private async notify(rule: AlertRule, state: string, value: number, now: number) {
    try {
      await this.fetchImpl(rule.webhook_url!, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({
          rule: { id: rule.id, name: rule.name, query: rule.query },
          state,
          value,
          threshold: rule.threshold,
          comparator: rule.comparator,
          window_seconds: rule.window_seconds,
          at: new Date(now).toISOString(),
        }),
        signal: AbortSignal.timeout(5000),
      });
    } catch (err) {
      // Webhook failures must not block evaluation of other rules.
      this.deps.log.warn({ err, ruleId: rule.id }, "alert webhook failed");
    }
  }
}
