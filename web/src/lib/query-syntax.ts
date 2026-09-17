// Client-side mirror of the engine's query lexer, used only for syntax
// highlighting and the "terms to highlight in results" list. The engine
// remains the source of truth for parsing and error reporting.

export type TokenKind = "keyword" | "field" | "fieldValue" | "operator" | "quoted" | "word" | "space" | "negation";

export interface Token {
  kind: TokenKind;
  text: string;
}

const FIELDS = new Set(["level", "service"]);

export function lexQuery(q: string): Token[] {
  const out: Token[] = [];
  let i = 0;
  while (i < q.length) {
    const c = q[i]!;
    if (/\s/.test(c)) {
      let j = i;
      while (j < q.length && /\s/.test(q[j]!)) j++;
      out.push({ kind: "space", text: q.slice(i, j) });
      i = j;
    } else if (c === "(" || c === ")") {
      out.push({ kind: "operator", text: c });
      i++;
    } else if (c === "-" && i + 1 < q.length && !/\s/.test(q[i + 1]!)) {
      out.push({ kind: "negation", text: "-" });
      i++;
    } else if (c === '"') {
      let j = i + 1;
      while (j < q.length && q[j] !== '"') j++;
      out.push({ kind: "quoted", text: q.slice(i, Math.min(j + 1, q.length)) });
      i = j + 1;
    } else {
      let j = i;
      while (j < q.length && !/[\s()"]/.test(q[j]!)) j++;
      const word = q.slice(i, j);
      const colon = word.indexOf(":");
      if (word === "AND" || word === "OR" || word === "NOT") {
        out.push({ kind: "keyword", text: word });
      } else if (colon > 0 && FIELDS.has(word.slice(0, colon))) {
        out.push({ kind: "field", text: word.slice(0, colon + 1) });
        if (colon + 1 < word.length) out.push({ kind: "fieldValue", text: word.slice(colon + 1) });
      } else {
        out.push({ kind: "word", text: word });
      }
      i = j;
    }
  }
  return out;
}

/** Lowercased free-text terms (not fields, not negated) to highlight in hits. */
export function highlightTerms(q: string): string[] {
  const tokens = lexQuery(q);
  const terms: string[] = [];
  let negated = false;
  for (const t of tokens) {
    if (t.kind === "negation" || (t.kind === "keyword" && t.text === "NOT")) {
      negated = true;
      continue;
    }
    if (t.kind === "word" || t.kind === "quoted") {
      if (!negated) {
        for (const part of t.text.toLowerCase().split(/[^a-z0-9_.-]+/)) {
          const trimmed = part.replace(/^[.-]+|[.-]+$/g, "");
          if (trimmed) terms.push(trimmed);
        }
      }
    }
    if (t.kind !== "space") negated = false;
  }
  return [...new Set(terms)];
}
