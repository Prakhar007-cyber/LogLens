#include "loglens/query.h"

#include "loglens/tokenizer.h"

#include <cctype>

namespace loglens {
namespace {

using Node = QueryNode;
using NodePtr = std::unique_ptr<QueryNode>;

struct Token {
    enum class Type { Word, Quoted, LParen, RParen, And, Or, Not, End };
    Type type = Type::End;
    std::string text;
    std::size_t pos = 0;
};

constexpr std::size_t kMaxQueryLength = 4096;
constexpr int kMaxDepth = 64;

class Lexer {
public:
    explicit Lexer(std::string_view s) : s_(s) {}

    Token next() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
        Token t;
        t.pos = i_;
        if (i_ >= s_.size()) return t;
        const char c = s_[i_];
        if (c == '(') { ++i_; t.type = Token::Type::LParen; return t; }
        if (c == ')') { ++i_; t.type = Token::Type::RParen; return t; }
        if (c == '-' && (i_ + 1 < s_.size()) && !std::isspace(static_cast<unsigned char>(s_[i_ + 1]))) {
            // Leading '-' is NOT only at the start of a word ("-debug").
            ++i_;
            t.type = Token::Type::Not;
            return t;
        }
        if (c == '"') {
            const std::size_t start = ++i_;
            while (i_ < s_.size() && s_[i_] != '"') ++i_;
            if (i_ >= s_.size()) throw QueryError("unterminated quote", t.pos);
            t.type = Token::Type::Quoted;
            t.text = std::string(s_.substr(start, i_ - start));
            ++i_;
            return t;
        }
        const std::size_t start = i_;
        while (i_ < s_.size() && !std::isspace(static_cast<unsigned char>(s_[i_])) && s_[i_] != '(' &&
               s_[i_] != ')' && s_[i_] != '"') {
            ++i_;
        }
        t.text = std::string(s_.substr(start, i_ - start));
        if (t.text == "AND") t.type = Token::Type::And;
        else if (t.text == "OR") t.type = Token::Type::Or;
        else if (t.text == "NOT") t.type = Token::Type::Not;
        else t.type = Token::Type::Word;
        return t;
    }

private:
    std::string_view s_;
    std::size_t i_ = 0;
};

NodePtr make(Node::Kind k) {
    auto n = std::make_unique<Node>();
    n->kind = k;
    return n;
}

class Parser {
public:
    explicit Parser(std::string_view s) : lex_(s) { advance(); }

    NodePtr parse() {
        if (cur_.type == Token::Type::End) return make(Node::Kind::All);
        auto n = parse_or(0);
        if (cur_.type != Token::Type::End) throw QueryError("unexpected '" + describe(cur_) + "'", cur_.pos);
        return n;
    }

private:
    static std::string describe(const Token& t) {
        switch (t.type) {
            case Token::Type::RParen: return ")";
            case Token::Type::LParen: return "(";
            case Token::Type::End: return "end of query";
            default: return t.text.empty() ? "token" : t.text;
        }
    }

    void advance() { cur_ = lex_.next(); }

    bool starts_unary() const {
        return cur_.type == Token::Type::Word || cur_.type == Token::Type::Quoted ||
               cur_.type == Token::Type::LParen || cur_.type == Token::Type::Not;
    }

    NodePtr parse_or(int depth) {
        auto left = parse_and(depth);
        if (cur_.type != Token::Type::Or) return left;
        auto n = make(Node::Kind::Or);
        n->children.push_back(std::move(left));
        while (cur_.type == Token::Type::Or) {
            advance();
            n->children.push_back(parse_and(depth));
        }
        return n;
    }

    NodePtr parse_and(int depth) {
        auto left = parse_unary(depth);
        if (cur_.type != Token::Type::And && !starts_unary()) return left;
        auto n = make(Node::Kind::And);
        n->children.push_back(std::move(left));
        while (cur_.type == Token::Type::And || starts_unary()) {
            if (cur_.type == Token::Type::And) advance();
            n->children.push_back(parse_unary(depth));
        }
        return n;
    }

    NodePtr parse_unary(int depth) {
        if (depth > kMaxDepth) throw QueryError("query nested too deeply", cur_.pos);
        if (cur_.type == Token::Type::Not) {
            advance();
            auto n = make(Node::Kind::Not);
            n->children.push_back(parse_unary(depth + 1));
            return n;
        }
        return parse_primary(depth);
    }

    NodePtr parse_primary(int depth) {
        const Token t = cur_;
        switch (t.type) {
            case Token::Type::LParen: {
                advance();
                if (cur_.type == Token::Type::RParen) throw QueryError("empty parentheses", cur_.pos);
                auto n = parse_or(depth + 1);
                if (cur_.type != Token::Type::RParen) throw QueryError("expected ')'", cur_.pos);
                advance();
                return n;
            }
            case Token::Type::Quoted:
                advance();
                return terms_node(t.text, t.pos);
            case Token::Type::Word:
                advance();
                return word_node(t);
            case Token::Type::End:
                throw QueryError("unexpected end of query", t.pos);
            default:
                throw QueryError("unexpected '" + describe(t) + "'", t.pos);
        }
    }

    NodePtr word_node(const Token& t) {
        const auto colon = t.text.find(':');
        if (colon != std::string::npos && colon > 0) {
            const std::string field = t.text.substr(0, colon);
            const std::string value = t.text.substr(colon + 1);
            if (field == "level") return level_node(value, t.pos);
            if (field == "service") {
                if (value.empty()) throw QueryError("service: needs a value", t.pos);
                auto n = make(Node::Kind::Service);
                n->value = value;
                return n;
            }
            // Unknown "field:" prefixes fall through and are searched as text
            // ("error:" in a message, "http://..." etc).
        }
        return terms_node(t.text, t.pos);
    }

    NodePtr level_node(std::string_view value, std::size_t pos) {
        std::string_view op = "=";
        for (std::string_view candidate : {">=", "<=", ">", "<"}) {
            if (value.substr(0, candidate.size()) == candidate) {
                op = candidate;
                value.remove_prefix(candidate.size());
                break;
            }
        }
        auto lvl = parse_level(value);
        if (!lvl) throw QueryError("unknown level '" + std::string(value) + "'", pos);
        auto n = make(Node::Kind::Level);
        const int v = static_cast<int>(*lvl);
        for (int i = 0; i < static_cast<int>(kLevelCount); ++i) {
            const bool keep = (op == "=" && i == v) || (op == ">=" && i >= v) ||
                              (op == ">" && i > v) || (op == "<=" && i <= v) || (op == "<" && i < v);
            if (keep) n->levels.push_back(static_cast<Level>(i));
        }
        return n;
    }

    NodePtr terms_node(std::string_view text, std::size_t pos) {
        auto terms = tokenizer_.tokenize(text);
        if (terms.empty()) throw QueryError("'" + std::string(text) + "' contains no searchable terms", pos);
        if (terms.size() == 1) {
            auto n = make(Node::Kind::Term);
            n->value = std::move(terms.front());
            return n;
        }
        auto n = make(Node::Kind::And);
        for (auto& term : terms) {
            auto c = make(Node::Kind::Term);
            c->value = std::move(term);
            n->children.push_back(std::move(c));
        }
        return n;
    }

    Lexer lex_;
    Token cur_;
    Tokenizer tokenizer_;
};

}  // namespace

std::unique_ptr<QueryNode> parse_query(std::string_view text) {
    if (text.size() > kMaxQueryLength) throw QueryError("query too long", kMaxQueryLength);
    return Parser(text).parse();
}

std::string QueryNode::to_string() const {
    switch (kind) {
        case Kind::All: return "*";
        case Kind::Term: return value;
        case Kind::Service: return "service=" + value;
        case Kind::Level: {
            std::string s = "level=";
            for (std::size_t i = 0; i < levels.size(); ++i) {
                if (i) s += '|';
                s += loglens::to_string(levels[i]);
            }
            return s;
        }
        case Kind::Not: return "(NOT " + children.front()->to_string() + ")";
        case Kind::And:
        case Kind::Or: {
            std::string s = kind == Kind::And ? "(AND" : "(OR";
            for (const auto& c : children) s += " " + c->to_string();
            return s + ")";
        }
    }
    return "?";
}

}  // namespace loglens
