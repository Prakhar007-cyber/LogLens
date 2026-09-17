import { Bar, BarChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";

import { formatAxis, formatTs } from "@/lib/time";
import { formatNumber } from "@/lib/utils";

interface Props {
  buckets: Array<{ start: number; count: number }>;
  bucketMs: number;
  height?: number;
  onSelect?(from: number, to: number): void;
}

/** Log volume over time. Clicking a bar zooms the search into that bucket. */
export function Histogram({ buckets, bucketMs, height = 120, onSelect }: Props) {
  const span = buckets.length ? buckets[buckets.length - 1]!.start + bucketMs - buckets[0]!.start : 0;
  return (
    <div style={{ height }} className="w-full">
      <ResponsiveContainer width="100%" height="100%">
        <BarChart data={buckets} margin={{ top: 4, right: 4, bottom: 0, left: -12 }} barCategoryGap={1}>
          <CartesianGrid vertical={false} stroke="var(--color-border)" strokeDasharray="3 3" />
          <XAxis
            dataKey="start"
            tickFormatter={(v: number) => formatAxis(v, span)}
            tick={{ fill: "var(--color-muted-foreground)", fontSize: 11 }}
            axisLine={false}
            tickLine={false}
            minTickGap={40}
          />
          <YAxis
            tickFormatter={(v: number) => formatNumber(v)}
            tick={{ fill: "var(--color-muted-foreground)", fontSize: 11 }}
            axisLine={false}
            tickLine={false}
            width={48}
            allowDecimals={false}
          />
          <Tooltip
            cursor={{ fill: "var(--color-accent)" }}
            contentStyle={{
              background: "var(--color-popover)",
              border: "1px solid var(--color-border)",
              borderRadius: 6,
              fontSize: 12,
            }}
            labelFormatter={(v) => formatTs(Number(v))}
            formatter={(v) => [formatNumber(Number(v)), "lines"]}
          />
          <Bar
            dataKey="count"
            fill="var(--color-primary)"
            radius={[2, 2, 0, 0]}
            className={onSelect ? "cursor-pointer" : undefined}
            onClick={(d) => {
              const start = Number((d as { payload?: { start: number } }).payload?.start);
              if (onSelect && Number.isFinite(start)) onSelect(start, start + bucketMs);
            }}
          />
        </BarChart>
      </ResponsiveContainer>
    </div>
  );
}
