#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace loglens {

// Splits free text into lowercase terms.
//
// A term is a maximal run of ASCII letters, digits, '_' , '.' or '-' with
// leading/trailing '.'/'-' trimmed. Keeping '.', '-' and '_' inside a term
// means identifiers like "user-svc", "db.query" and "req_id" stay
// searchable as one token, which is what people type when grepping logs.
// Non-ASCII bytes are treated as separators: simple and predictable, at the
// cost of not indexing non-English words (documented trade-off).
struct TokenizerOptions {
    std::size_t min_length = 1;
    std::size_t max_length = 64;  // longer runs (hashes, base64 blobs) are dropped
};

class Tokenizer {
public:
    Tokenizer() = default;
    explicit Tokenizer(TokenizerOptions options) : options_(options) {}

    // Appends terms to `out` in order of appearance (duplicates kept).
    void tokenize(std::string_view text, std::vector<std::string>& out) const;
    std::vector<std::string> tokenize(std::string_view text) const;

    // Normalises a single query term the same way indexed terms are.
    // Returns an empty string if the term would not be indexed.
    std::string normalize(std::string_view term) const;

private:
    TokenizerOptions options_{};
};

}  // namespace loglens
