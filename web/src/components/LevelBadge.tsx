import type { Level } from "@/lib/types";
import { cn } from "@/lib/utils";

const styles: Record<Level, string> = {
  trace: "text-level-trace bg-level-trace/10",
  debug: "text-level-debug bg-level-debug/10",
  info: "text-level-info bg-level-info/10",
  warn: "text-level-warn bg-level-warn/12",
  error: "text-level-error bg-level-error/12",
  fatal: "text-level-fatal bg-level-fatal/15 font-semibold",
};

export function LevelBadge({ level, className }: { level: Level; className?: string }) {
  return (
    <span
      className={cn(
        "inline-flex w-14 justify-center rounded px-1.5 py-0.5 font-mono text-[11px] uppercase tracking-wide",
        styles[level],
        className,
      )}
    >
      {level}
    </span>
  );
}
