#pragma once

// Query language.
//
//   query    := or_expr?                      (empty query matches everything)
//   or_expr  := and_expr ( OR and_expr )*
//   and_expr := unary ( [AND] unary )*         (juxtaposition = AND)
//   unary    := ( NOT | '-' ) unary | primary
//   primary  := '(' or_expr ')' | field | word | "quoted words"
//   field    := level:VALUE | level:>=VALUE | level:>VALUE | level:<=VALUE | level:<VALUE
//             | service:VALUE
//
// Precedence: NOT > AND > OR, like most search engines. Keywords are
// case-sensitive uppercase (AND/OR/NOT) so the lowercase words "and", "or",
// "not" remain searchable terms.
//
// A word that tokenizes into several terms (e.g. "GET /api/users") becomes
// an AND of those terms; a quoted string behaves the same. Phrase/adjacency
// matching is NOT supported: the index stores no positions (trade-off:
// smaller index, faster ingest).
//
// Time range, project and limit are request parameters, not query syntax,
// so the gateway can enforce tenancy without string manipulation.

#include "loglens/log_entry.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace loglens {

class QueryError : public std::runtime_error {
public:
    QueryError(const std::string& msg, std::size_t pos)
        : std::runtime_error(msg + " (at position " + std::to_string(pos) + ")"), position(pos) {}
    std::size_t position;
};

struct QueryNode {
    enum class Kind { All, Term, Level, Service, And, Or, Not };
    Kind kind = Kind::All;
    std::string value;                     // normalised term or service name
    std::vector<Level> levels;             // for Kind::Level (a comparison expands to a set)
    std::vector<std::unique_ptr<QueryNode>> children;

    std::string to_string() const;  // canonical s-expression, for tests/debugging
};

std::unique_ptr<QueryNode> parse_query(std::string_view text);

}  // namespace loglens
