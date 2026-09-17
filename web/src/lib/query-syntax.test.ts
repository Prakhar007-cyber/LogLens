import { describe, expect, it } from "vitest";

import { highlightTerms, lexQuery } from "./query-syntax";

describe("lexQuery", () => {
  it("classifies keywords, fields, operators and words", () => {
    const kinds = lexQuery('level:>=warn AND (timeout OR "conn reset") -debug').map((t) => `${t.kind}:${t.text}`);
    expect(kinds).toEqual([
      "field:level:",
      "fieldValue:>=warn",
      "space: ",
      "keyword:AND",
      "space: ",
      "operator:(",
      "word:timeout",
      "space: ",
      "keyword:OR",
      "space: ",
      'quoted:"conn reset"',
      "operator:)",
      "space: ",
      "negation:-",
      "word:debug",
    ]);
  });

  it("round-trips the original text exactly", () => {
    for (const q of ["", "a  b", '"unterminated', "service:api-gw host:db01 (x", "- lonely"]) {
      expect(
        lexQuery(q)
          .map((t) => t.text)
          .join(""),
      ).toBe(q);
    }
  });

  it("treats lowercase and/or/not and unknown fields as words", () => {
    expect(lexQuery("and host:x").map((t) => t.kind)).toEqual(["word", "space", "word"]);
  });
});

describe("highlightTerms", () => {
  it("returns positive free-text terms only", () => {
    expect(highlightTerms('Timeout level:error -debug NOT trace "Conn Reset" GET /api/users')).toEqual([
      "timeout",
      "conn",
      "reset",
      "get",
      "api",
      "users",
    ]);
  });
});
