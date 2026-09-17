import { HelpCircle } from "lucide-react";
import { forwardRef, useRef, type KeyboardEvent } from "react";

import { Dialog, DialogContent, DialogDescription, DialogHeader, DialogTitle, DialogTrigger } from "@/components/ui/dialog";
import { type TokenKind, lexQuery } from "@/lib/query-syntax";
import { cn } from "@/lib/utils";

const colors: Record<TokenKind, string> = {
  keyword: "text-primary font-semibold",
  field: "text-level-debug",
  fieldValue: "text-level-warn",
  operator: "text-muted-foreground",
  quoted: "text-level-info",
  negation: "text-destructive font-semibold",
  word: "text-foreground",
  space: "",
};

interface Props {
  value: string;
  onChange(v: string): void;
  onSubmit?(): void;
  placeholder?: string;
  className?: string;
  invalid?: boolean;
  "aria-label"?: string;
}

/**
 * Single-line query editor with syntax highlighting. A transparent <input>
 * sits on top of a highlighted mirror, so native editing, selection, IME
 * and accessibility all keep working; only the colours come from the mirror.
 */
export const QueryInput = forwardRef<HTMLInputElement, Props>(function QueryInput(
  { value, onChange, onSubmit, placeholder, className, invalid, ...rest },
  ref,
) {
  const mirror = useRef<HTMLDivElement>(null);
  const onKey = (e: KeyboardEvent<HTMLInputElement>) => {
    if (e.key === "Enter") {
      e.preventDefault();
      onSubmit?.();
    }
  };
  const shared = "px-3 py-2 font-mono text-sm leading-5 whitespace-pre";
  return (
    <div
      className={cn(
        "relative flex h-10 w-full items-center rounded-md border border-input bg-background/60 focus-within:ring-2 focus-within:ring-ring",
        invalid && "border-destructive",
        className,
      )}
    >
      <div ref={mirror} aria-hidden className={cn(shared, "pointer-events-none absolute inset-0 overflow-hidden pr-10")}>
        {lexQuery(value).map((t, i) => (
          <span key={i} className={colors[t.kind]}>
            {t.text}
          </span>
        ))}
      </div>
      <input
        ref={ref}
        value={value}
        spellCheck={false}
        autoComplete="off"
        placeholder={placeholder}
        aria-invalid={invalid}
        aria-label={rest["aria-label"] ?? "Query"}
        onChange={(e) => onChange(e.target.value)}
        onKeyDown={onKey}
        onScroll={(e) => {
          if (mirror.current) mirror.current.scrollLeft = e.currentTarget.scrollLeft;
        }}
        className={cn(
          shared,
          "relative w-full bg-transparent pr-10 text-transparent caret-foreground outline-none placeholder:text-muted-foreground selection:text-transparent",
        )}
      />
      <SyntaxHelp />
    </div>
  );
});

function SyntaxHelp() {
  const rows: Array<[string, string]> = [
    ["timeout", "lines containing the word (case-insensitive)"],
    ["upstream timeout", "both words (implicit AND)"],
    ["deadlock OR declined", "either word"],
    ["-debug  /  NOT debug", "exclude"],
    ['"connection reset"', "all words in the quotes"],
    ["level:error", "exact level"],
    ["level:>=warn", "warn, error and fatal"],
    ["service:payments", "exact service name"],
    ["(a OR b) c", "grouping; NOT > AND > OR"],
  ];
  return (
    <Dialog>
      <DialogTrigger
        className="absolute right-2 rounded p-1 text-muted-foreground hover:text-foreground focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring"
        aria-label="Query syntax help"
      >
        <HelpCircle className="h-4 w-4" />
      </DialogTrigger>
      <DialogContent className="max-w-xl">
        <DialogHeader>
          <DialogTitle>Query syntax</DialogTitle>
          <DialogDescription>
            Words match whole tokens; identifiers like <code>user-svc</code>, <code>db.query</code> and IPs stay whole.
          </DialogDescription>
        </DialogHeader>
        <table className="w-full text-sm">
          <tbody>
            {rows.map(([q, d]) => (
              <tr key={q} className="border-t">
                <td className="py-2 pr-4 font-mono text-xs whitespace-nowrap">{q}</td>
                <td className="py-2 text-muted-foreground">{d}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </DialogContent>
    </Dialog>
  );
}
