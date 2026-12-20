#include "fedgraph/query.hpp"

#include <algorithm>
#include <cctype>

namespace fedgraph {

namespace {

class Lexer {
public:
  explicit Lexer(std::string_view text) : text_(text) {}

  void SkipSpace() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == '#') {
        while (pos_ < text_.size() && text_[pos_] != '\n') ++pos_;
      } else if (std::isspace(static_cast<unsigned char>(c)) != 0) {
        ++pos_;
      } else {
        break;
      }
    }
  }

  [[nodiscard]] bool AtEnd() {
    SkipSpace();
    return pos_ >= text_.size();
  }

  char Peek() {
    SkipSpace();
    return pos_ < text_.size() ? text_[pos_] : '\0';
  }

  void Expect(char c) {
    if (Peek() != c) Fail(std::string("expected '") + c + "'");
    ++pos_;
  }

  bool Accept(char c) {
    if (Peek() != c) return false;
    ++pos_;
    return true;
  }

  // Case-insensitive keyword.
  bool AcceptKeyword(std::string_view kw) {
    SkipSpace();
    if (text_.size() - pos_ < kw.size()) return false;
    for (std::size_t i = 0; i < kw.size(); ++i) {
      if (std::toupper(static_cast<unsigned char>(text_[pos_ + i])) != kw[i]) return false;
    }
    const std::size_t end = pos_ + kw.size();
    if (end < text_.size() && IsNameChar(text_[end])) return false;
    pos_ = end;
    return true;
  }

  std::string Variable() {
    Expect('?');
    const std::size_t start = pos_;
    while (pos_ < text_.size() && IsNameChar(text_[pos_])) ++pos_;
    if (pos_ == start) Fail("empty variable name");
    return std::string(text_.substr(start, pos_ - start));
  }

  std::string Iri() {
    Expect('<');
    const std::size_t end = text_.find('>', pos_);
    if (end == std::string_view::npos) Fail("unterminated <predicate>");
    std::string name(text_.substr(pos_, end - pos_));
    if (name.empty()) Fail("empty <predicate>");
    pos_ = end + 1;
    return name;
  }

  std::string Literal() {
    Expect('"');
    std::string out;
    while (pos_ < text_.size() && text_[pos_] != '"') {
      if (text_[pos_] == '\\' && pos_ + 1 < text_.size()) ++pos_;
      out.push_back(text_[pos_++]);
    }
    if (pos_ >= text_.size()) Fail("unterminated string literal");
    ++pos_;
    return out;
  }

  Term ParseTerm() {
    const char c = Peek();
    if (c == '?') return Term::Var(Variable());
    if (c == '"') return Term::Const(Literal());
    Fail("expected ?variable or \"constant\"");
  }

  [[noreturn]] void Fail(const std::string& what) const {
    throw ParseError(what + " at offset " + std::to_string(pos_));
  }

private:
  static bool IsNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
  }

  std::string_view text_;
  std::size_t pos_ = 0;
};

}  // namespace

std::vector<std::string> Query::AllVars() const {
  std::vector<std::string> vars;
  auto add = [&](const Term& t) {
    if (t.IsVar() && std::find(vars.begin(), vars.end(), t.text) == vars.end()) {
      vars.push_back(t.text);
    }
  };
  for (const auto& p : where) {
    add(p.s);
    add(p.o);
  }
  return vars;
}

std::vector<std::string> Query::Projection() const {
  return select_all ? AllVars() : select;
}

Query ParseQuery(std::string_view text) {
  Lexer lx(text);
  Query q;
  if (!lx.AcceptKeyword("SELECT")) lx.Fail("expected SELECT");
  if (lx.Accept('*')) {
    q.select_all = true;
  } else {
    while (lx.Peek() == '?') q.select.push_back(lx.Variable());
    if (q.select.empty()) lx.Fail("expected * or at least one ?variable after SELECT");
  }
  if (!lx.AcceptKeyword("WHERE")) lx.Fail("expected WHERE");
  lx.Expect('{');
  while (!lx.Accept('}')) {
    TriplePattern p;
    p.s = lx.ParseTerm();
    p.pred = lx.Iri();
    p.o = lx.ParseTerm();
    q.where.push_back(std::move(p));
    if (!lx.Accept('.')) {
      lx.Expect('}');
      break;
    }
  }
  if (!lx.AtEnd()) lx.Fail("unexpected text after '}'");
  if (q.where.empty()) throw ParseError("empty WHERE block");

  const auto vars = q.AllVars();
  for (const auto& v : q.select) {
    if (std::find(vars.begin(), vars.end(), v) == vars.end()) {
      throw ParseError("selected variable ?" + v + " does not appear in WHERE");
    }
  }
  return q;
}

}  // namespace fedgraph
