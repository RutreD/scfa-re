// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see UiVecSvg.h. All in doubles, and rounded only when the pack is built.
#include "moho/ui/UiVecSvg.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>

namespace moho
{
  namespace
  {
    struct VecError
    {
      std::string why;
    };

    [[noreturn]] void Fail(
      std::string why
    )
    {
      throw VecError{std::move(why)};
    }

    // ------------------------------------------------------------------------------------------ text and numbers

    bool IsSpace(
      const char c
    )
    {
      return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    }

    bool IsDigit(
      const char c
    )
    {
      return c >= '0' && c <= '9';
    }

    std::string_view Trim(
      std::string_view s
    )
    {
      while (!s.empty() && IsSpace(s.front())) {
        s.remove_prefix(1);
      }
      while (!s.empty() && IsSpace(s.back())) {
        s.remove_suffix(1);
      }
      return s;
    }

    std::string_view RStrip(
      std::string_view s,
      const std::string_view chars
    )
    {
      while (!s.empty() && chars.find(s.back()) != std::string_view::npos) {
        s.remove_suffix(1);
      }
      return s;
    }

    std::string_view Strip(
      std::string_view s,
      const std::string_view chars
    )
    {
      while (!s.empty() && chars.find(s.front()) != std::string_view::npos) {
        s.remove_prefix(1);
      }
      return RStrip(s, chars);
    }

    /**
     * Python's float(): surrounding spaces allowed, the rest must be one number.
     */
    double ToNumber(
      const std::string_view text
    )
    {
      const std::string s(Trim(text));
      if (s.empty()) {
        Fail("a number is empty");
      }
      char* end = nullptr;
      const double value = std::strtod(s.c_str(), &end);
      if (end != s.c_str() + s.size()) {
        Fail("not a number: " + s);
      }
      return value;
    }

    /**
     * The length of the number [-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)? at `at`, or 0.
     */
    std::size_t MatchNumber(
      const std::string_view s,
      const std::size_t at
    )
    {
      std::size_t i = at;
      if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
        ++i;
      }
      const std::size_t mantissa = i;
      if (i < s.size() && IsDigit(s[i])) {
        while (i < s.size() && IsDigit(s[i])) {
          ++i;
        }
        if (i < s.size() && s[i] == '.') {
          ++i;
          while (i < s.size() && IsDigit(s[i])) {
            ++i;
          }
        }
      } else if (i + 1 < s.size() && s[i] == '.' && IsDigit(s[i + 1])) {
        ++i;
        while (i < s.size() && IsDigit(s[i])) {
          ++i;
        }
      } else {
        return 0;
      }
      if (i == mantissa) {
        return 0;
      }
      if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        std::size_t j = i + 1;
        if (j < s.size() && (s[j] == '-' || s[j] == '+')) {
          ++j;
        }
        if (j < s.size() && IsDigit(s[j])) {
          while (j < s.size() && IsDigit(s[j])) {
            ++j;
          }
          i = j;
        }
      }
      return i - at;
    }

    bool IsWholeNumber(
      const std::string_view s
    )
    {
      return !s.empty() && MatchNumber(s, 0) == s.size();
    }

    /**
     * Every number in `text`.
     */
    std::vector<double> Numbers(
      const std::string_view text
    )
    {
      std::vector<double> out;
      for (std::size_t i = 0; i < text.size();) {
        if (const std::size_t n = MatchNumber(text, i); n > 0) {
          out.push_back(ToNumber(text.substr(i, n)));
          i += n;
        } else {
          ++i;
        }
      }
      return out;
    }

    /**
     * Python's round() to an int: halves to even.
     */
    long long RoundHalfEven(
      const double v
    )
    {
      return static_cast<long long>(std::nearbyint(v));
    }

    // ------------------------------------------------------------------------------------------ XML

    struct Element
    {
      std::string tag; // local name when in the SVG namespace (or none), else "{uri}name"
      std::vector<std::pair<std::string, std::string>> attributes;
      std::vector<std::unique_ptr<Element>> children;

      [[nodiscard]] const std::string* Get(
        const std::string_view key
      ) const
      {
        for (const auto& [k, v] : attributes) {
          if (k == key) {
            return &v;
          }
        }
        return nullptr;
      }
      [[nodiscard]] std::string GetOr(
        const std::string_view key,
        const std::string_view fallback
      ) const
      {
        const std::string* v = Get(key);
        return v ? *v : std::string(fallback);
      }
    };

    constexpr std::string_view kSvgNamespace = "http://www.w3.org/2000/svg";

    class XmlReader
    {
    public:
      explicit XmlReader(
        const std::string_view text
      )
        : mText(text)
      {}

      std::unique_ptr<Element> Document()
      {
        std::unique_ptr<Element> root;
        std::vector<std::pair<std::string, std::string>> scope; // prefix -> namespace, innermost last
        Misc();
        if (!Starts("<")) {
          Fail("the document has no root element");
        }
        root = ReadElement(scope);
        Misc();
        if (mAt != mText.size()) {
          Fail("text after the root element");
        }
        return root;
      }

    private:
      bool Starts(
        const std::string_view s
      ) const
      {
        return mText.substr(mAt).starts_with(s);
      }

      void SkipTo(
        const std::string_view end
      )
      {
        const std::size_t found = mText.find(end, mAt);
        if (found == std::string_view::npos) {
          Fail("the document ends inside markup");
        }
        mAt = found + end.size();
      }

      /**
       * comments, processing instructions, doctypes and spaces between elements
       */
      void Misc()
      {
        for (;;) {
          while (mAt < mText.size() && IsSpace(mText[mAt])) {
            ++mAt;
          }
          if (Starts("<!--")) {
            SkipTo("-->");
          } else if (Starts("<?")) {
            SkipTo("?>");
          } else if (Starts("<!DOCTYPE")) {
            SkipTo(">");
          } else {
            return;
          }
        }
      }

      std::string Name()
      {
        const std::size_t start = mAt;
        while (mAt < mText.size()) {
          const char c = mText[mAt];
          if (IsSpace(c) || c == '=' || c == '>' || c == '/' || c == '<' || c == '"' || c == '\'') {
            break;
          }
          ++mAt;
        }
        if (mAt == start) {
          Fail("a name is missing in the markup");
        }
        return std::string(mText.substr(start, mAt - start));
      }

      static std::string Decode(
        const std::string_view raw
      )
      {
        std::string out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
          if (raw[i] != '&') {
            // attribute values normalise their whitespace characters to spaces (XML)
            out += (raw[i] == '\t' || raw[i] == '\n' || raw[i] == '\r') ? ' ' : raw[i];
            continue;
          }
          const std::size_t semi = raw.find(';', i);
          if (semi == std::string_view::npos) {
            Fail("an entity has no end");
          }
          const std::string_view entity = raw.substr(i + 1, semi - i - 1);
          if (entity == "amp") {
            out += '&';
          } else if (entity == "lt") {
            out += '<';
          } else if (entity == "gt") {
            out += '>';
          } else if (entity == "quot") {
            out += '"';
          } else if (entity == "apos") {
            out += '\'';
          } else if (entity.starts_with("#")) {
            const bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
            const std::string digits(entity.substr(hex ? 2 : 1));
            char* end = nullptr;
            const unsigned long code = std::strtoul(digits.c_str(), &end, hex ? 16 : 10);
            if (digits.empty() || *end != '\0' || code > 0x10ffff) {
              Fail("a character reference is broken");
            }
            // UTF-8
            if (code < 0x80) {
              out += static_cast<char>(code);
            } else if (code < 0x800) {
              out += static_cast<char>(0xc0 | (code >> 6));
              out += static_cast<char>(0x80 | (code & 0x3f));
            } else if (code < 0x10000) {
              out += static_cast<char>(0xe0 | (code >> 12));
              out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
              out += static_cast<char>(0x80 | (code & 0x3f));
            } else {
              out += static_cast<char>(0xf0 | (code >> 18));
              out += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
              out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
              out += static_cast<char>(0x80 | (code & 0x3f));
            }
          } else {
            Fail("entity &" + std::string(entity) + "; is not supported");
          }
          i = semi;
        }
        return out;
      }

      static std::string Resolve(
        const std::string& qualified,
        const std::vector<std::pair<std::string, std::string>>& scope
      )
      {
        const std::size_t colon = qualified.find(':');
        const std::string prefix = colon == std::string::npos ? std::string() : qualified.substr(0, colon);
        const std::string local = colon == std::string::npos ? qualified : qualified.substr(colon + 1);
        for (auto it = scope.rbegin(); it != scope.rend(); ++it) {
          if (it->first == prefix) {
            return it->second.empty() || it->second == kSvgNamespace ? local : "{" + it->second + "}" + local;
          }
        }
        if (!prefix.empty()) {
          Fail("namespace prefix " + prefix + " is not declared");
        }
        return local;
      }

      std::unique_ptr<Element> ReadElement(
        std::vector<std::pair<std::string, std::string>>& scope
      )
      {
        ++mAt; // '<'
        const std::string qualified = Name();
        auto element = std::make_unique<Element>();
        std::vector<std::pair<std::string, std::string>> raw;
        bool empty = false;
        for (;;) {
          while (mAt < mText.size() && IsSpace(mText[mAt])) {
            ++mAt;
          }
          if (mAt >= mText.size()) {
            Fail("the document ends inside a tag");
          }
          if (Starts("/>")) {
            mAt += 2;
            empty = true;
            break;
          }
          if (mText[mAt] == '>') {
            ++mAt;
            break;
          }
          std::string key = Name();
          while (mAt < mText.size() && IsSpace(mText[mAt])) {
            ++mAt;
          }
          if (mAt >= mText.size() || mText[mAt] != '=') {
            Fail("attribute " + key + " has no value");
          }
          ++mAt;
          while (mAt < mText.size() && IsSpace(mText[mAt])) {
            ++mAt;
          }
          if (mAt >= mText.size() || (mText[mAt] != '"' && mText[mAt] != '\'')) {
            Fail("attribute " + key + " is not quoted");
          }
          const char quote = mText[mAt++];
          const std::size_t end = mText.find(quote, mAt);
          if (end == std::string_view::npos) {
            Fail("attribute " + key + " has no end");
          }
          raw.emplace_back(std::move(key), Decode(mText.substr(mAt, end - mAt)));
          mAt = end + 1;
        }
        const std::size_t scopeSize = scope.size();
        for (const auto& [k, v] : raw) {
          if (k == "xmlns") {
            scope.emplace_back(std::string(), v);
          } else if (k.starts_with("xmlns:")) {
            scope.emplace_back(k.substr(6), v);
          }
        }
        element->tag = Resolve(qualified, scope);
        for (auto& [k, v] : raw) {
          if (k == "xmlns" || k.starts_with("xmlns:")) {
            continue;
          }
          // a prefixed attribute is in another namespace: kept under its prefix, which no lookup asks for
          element->attributes.emplace_back(std::move(k), std::move(v));
        }
        if (!empty) {
          for (;;) {
            // text between elements is not drawn
            while (mAt < mText.size() && mText[mAt] != '<') {
              ++mAt;
            }
            if (mAt >= mText.size()) {
              Fail("element " + qualified + " has no end");
            }
            if (Starts("</")) {
              mAt += 2;
              const std::string closing = Name();
              while (mAt < mText.size() && IsSpace(mText[mAt])) {
                ++mAt;
              }
              if (closing != qualified || mAt >= mText.size() || mText[mAt] != '>') {
                Fail("element " + qualified + " is closed by " + closing);
              }
              ++mAt;
              break;
            }
            if (Starts("<!--")) {
              SkipTo("-->");
            } else if (Starts("<![CDATA[")) {
              SkipTo("]]>");
            } else if (Starts("<?")) {
              SkipTo("?>");
            } else {
              element->children.push_back(ReadElement(scope));
            }
          }
        }
        scope.resize(scopeSize);
        return element;
      }

      std::string_view mText;
      std::size_t mAt = 0;
    };

    // ------------------------------------------------------------------------------------------ transforms

    using Matrix = std::array<double, 6>; // a b c d e f as SVG's matrix
    constexpr Matrix kIdentity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};

    Matrix Mul(
      const Matrix& m,
      const Matrix& n
    )
    {
      const auto [a, b, c, d, e, f] = m;
      const auto [a2, b2, c2, d2, e2, f2] = n;
      return {
        a * a2 + c * b2, b * a2 + d * b2, a * c2 + c * d2, b * c2 + d * d2, a * e2 + c * f2 + e, b * e2 + d * f2 + f
      };
    }

    UiVecPointD Apply(
      const Matrix& m,
      const UiVecPointD p
    )
    {
      return {m[0] * p.x + m[2] * p.y + m[4], m[1] * p.x + m[3] * p.y + m[5]};
    }

    double ScaleOf(
      const Matrix& m
    )
    {
      return std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
    }

    double Radians(
      const double degrees
    )
    {
      return degrees * (std::numbers::pi / 180.0);
    }

    Matrix ParseTransform(
      const std::string_view text
    )
    {
      Matrix m = kIdentity;
      std::size_t i = 0;
      // ([a-zA-Z]+)\s*\(([^)]*)\), found anywhere
      while (i < text.size()) {
        if (!std::isalpha(static_cast<unsigned char>(text[i]))) {
          ++i;
          continue;
        }
        const std::size_t nameStart = i;
        while (i < text.size() && std::isalpha(static_cast<unsigned char>(text[i]))) {
          ++i;
        }
        const std::string_view name = text.substr(nameStart, i - nameStart);
        std::size_t j = i;
        while (j < text.size() && IsSpace(text[j])) {
          ++j;
        }
        if (j >= text.size() || text[j] != '(') {
          continue;
        }
        const std::size_t close = text.find(')', j + 1);
        if (close == std::string_view::npos) {
          continue;
        }
        const std::string_view args = text.substr(j + 1, close - j - 1);
        i = close + 1;
        const std::vector<double> v = Numbers(args);
        Matrix t{};
        if (name == "translate" && !v.empty()) {
          t = {1, 0, 0, 1, v[0], v.size() > 1 ? v[1] : 0.0};
        } else if (name == "scale" && !v.empty()) {
          t = {v[0], 0, 0, v.size() > 1 ? v[1] : v[0], 0, 0};
        } else if (name == "rotate" && !v.empty()) {
          const double r = Radians(v[0]);
          t = {std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0, 0};
          if (v.size() == 3) {
            t = Mul(Mul({1, 0, 0, 1, v[1], v[2]}, t), {1, 0, 0, 1, -v[1], -v[2]});
          }
        } else if (name == "matrix" && v.size() == 6) {
          t = {v[0], v[1], v[2], v[3], v[4], v[5]};
        } else {
          Fail("transform " + std::string(name) + "(" + std::string(args) + ") is not supported");
        }
        m = Mul(m, t);
      }
      return m;
    }

    // ------------------------------------------------------------------------------------------ colours

    std::uint32_t ParseColor(
      const std::string_view raw
    )
    {
      const std::string_view text = Trim(raw);
      if (text.starts_with("#")) {
        std::string h(text.substr(1));
        if (h.size() == 3) {
          h = {h[0], h[0], h[1], h[1], h[2], h[2]};
        }
        if (h.size() != 6 || h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
          Fail("colour " + std::string(text));
        }
        return 0xff000000u | static_cast<std::uint32_t>(std::strtoul(h.c_str(), nullptr, 16));
      }
      if ((text.starts_with("rgb(") || text.starts_with("rgba(")) && text.ends_with(")")) {
        const std::string_view inner = text.substr(text.find('(') + 1, text.size() - text.find('(') - 2);
        std::vector<std::string_view> parts;
        std::size_t start = 0;
        for (;;) {
          const std::size_t comma = inner.find(',', start);
          parts.push_back(
            Trim(inner.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start))
          );
          if (comma == std::string_view::npos) {
            break;
          }
          start = comma + 1;
        }
        if (parts.size() < 3) {
          Fail("colour " + std::string(text));
        }
        std::uint32_t rgb[3];
        for (int k = 0; k < 3; ++k) {
          const bool percent = parts[k].ends_with("%");
          rgb[k] = static_cast<std::uint32_t>(RoundHalfEven(ToNumber(RStrip(parts[k], "%")) * (percent ? 2.55 : 1.0)));
        }
        const std::uint32_t a =
          parts.size() > 3 ? static_cast<std::uint32_t>(RoundHalfEven(ToNumber(parts[3]) * 255.0)) : 255u;
        return (a << 24) | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
      }
      static constexpr std::pair<std::string_view, std::uint32_t> kNamed[] = {
        {"black", 0x000000u},
        {"white", 0xffffffu},
        {"red", 0xff0000u},
        {"green", 0x008000u},
        {"blue", 0x0000ffu},
        {"yellow", 0xffff00u},
        {"gray", 0x808080u},
        {"grey", 0x808080u},
        {"orange", 0xffa500u},
      };
      for (const auto& [name, rgb] : kNamed) {
        if (text == name) {
          return 0xff000000u | rgb;
        }
      }
      Fail("colour " + std::string(text) + " is not supported");
    }

    std::uint32_t WithAlpha(
      const std::uint32_t argb,
      const double opacity
    )
    {
      const auto a = static_cast<std::uint32_t>(
        RoundHalfEven(static_cast<double>((argb >> 24) & 0xffu) * std::max(0.0, std::min(1.0, opacity)))
      );
      return (a << 24) | (argb & 0xffffffu);
    }

    // ------------------------------------------------------------------------------------------ outlines

    struct Segment
    {
      char kind = 'L'; // L, Q or C
      UiVecPointD p[4];
      int count = 2;
      [[nodiscard]] UiVecPointD Last() const
      {
        return p[count - 1];
      }
    };
    using Subpath = std::vector<Segment>;

    Segment Line(
      const UiVecPointD a,
      const UiVecPointD b
    )
    {
      Segment s;
      s.kind = 'L';
      s.p[0] = a;
      s.p[1] = b;
      s.count = 2;
      return s;
    }

    double Angle(
      const double ux,
      const double uy,
      const double vx,
      const double vy
    )
    {
      return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    }

    /**
     * SVG endpoint arc to cubics (the SVG spec's appendix: centre form, then quarter-turn pieces).
     */
    std::vector<Segment> ArcToCubics(
      const UiVecPointD p0,
      double rx,
      double ry,
      const double phi,
      const bool large,
      const bool sweep,
      const UiVecPointD p1
    )
    {
      if (p0 == p1) {
        return {};
      }
      if (rx == 0.0 || ry == 0.0) {
        return {Line(p0, p1)};
      }
      rx = std::fabs(rx);
      ry = std::fabs(ry);
      const double cosP = std::cos(phi);
      const double sinP = std::sin(phi);
      const double dx = (p0.x - p1.x) / 2.0;
      const double dy = (p0.y - p1.y) / 2.0;
      const double x1 = cosP * dx + sinP * dy;
      const double y1 = -sinP * dx + cosP * dy;
      const double lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
      if (lam > 1.0) {
        const double s = std::sqrt(lam);
        rx = rx * s;
        ry = ry * s;
      }
      const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
      const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
      double co = den != 0.0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
      if (large == sweep) {
        co = -co;
      }
      const double cx1 = co * rx * y1 / ry;
      const double cy1 = -co * ry * x1 / rx;
      const double cx = cosP * cx1 - sinP * cy1 + (p0.x + p1.x) / 2.0;
      const double cy = sinP * cx1 + cosP * cy1 + (p0.y + p1.y) / 2.0;
      const double t1 = Angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
      double dt = Angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
      if (!sweep && dt > 0) {
        dt -= 2 * std::numbers::pi;
      } else if (sweep && dt < 0) {
        dt += 2 * std::numbers::pi;
      }
      const int pieces = std::max(1, static_cast<int>(std::ceil(std::fabs(dt) / (std::numbers::pi / 2) - 1e-9)));
      const double step = dt / pieces;
      const double k = 4.0 / 3.0 * std::tan(step / 4.0);
      const auto toWorld = [&](const double x, const double y) {
        return UiVecPointD{cosP * x - sinP * y + cx, sinP * x + cosP * y + cy};
      };
      std::vector<Segment> out;
      UiVecPointD prev = p0;
      for (int i = 0; i < pieces; ++i) {
        const double a0 = t1 + step * i;
        const double a1 = t1 + step * (i + 1);
        const UiVecPointD e0{rx * std::cos(a0), ry * std::sin(a0)};
        const UiVecPointD e1{rx * std::cos(a1), ry * std::sin(a1)};
        const UiVecPointD d0{-rx * std::sin(a0), ry * std::cos(a0)};
        const UiVecPointD d1{-rx * std::sin(a1), ry * std::cos(a1)};
        const UiVecPointD c1 = toWorld(e0.x + k * d0.x, e0.y + k * d0.y);
        const UiVecPointD c2 = toWorld(e1.x - k * d1.x, e1.y - k * d1.y);
        const UiVecPointD end = i == pieces - 1 ? p1 : toWorld(e1.x, e1.y);
        Segment s;
        s.kind = 'C';
        s.p[0] = prev;
        s.p[1] = c1;
        s.p[2] = c2;
        s.p[3] = end;
        s.count = 4;
        out.push_back(s);
        prev = end;
      }
      return out;
    }

    /**
     * What a path has made so far: subpaths of segments, a move closing the one before.
     */
    struct PathBuilder
    {
      std::vector<Subpath> subpaths;
      Subpath cur;
      UiVecPointD pos;
      UiVecPointD start;

      void Move(
        const UiVecPointD p
      )
      {
        if (!cur.empty()) {
          subpaths.push_back(std::move(cur));
          cur.clear();
        }
        pos = start = p;
      }
      void LineTo(
        const UiVecPointD p
      )
      {
        cur.push_back(Line(pos, p));
        pos = p;
      }
      void ArcTo(
        const double rx,
        const double ry,
        const double rotation,
        const bool large,
        const bool sweep,
        const UiVecPointD p
      )
      {
        for (const Segment& s : ArcToCubics(pos, rx, ry, Radians(rotation), large, sweep, p)) {
          cur.push_back(s);
        }
        pos = p;
      }
      void Close()
      {
        if (!cur.empty()) {
          if (!(pos == start)) {
            cur.push_back(Line(pos, start));
          }
          subpaths.push_back(std::move(cur));
          cur.clear();
        }
        pos = start;
      }
      std::vector<Subpath> Finish()
      {
        if (!cur.empty()) {
          subpaths.push_back(std::move(cur));
          cur.clear();
        }
        return std::move(subpaths);
      }
    };

    bool IsCommand(
      const char c
    )
    {
      return std::strchr("MmLlHhVvCcSsQqTtAaZz", c) != nullptr && c != '\0';
    }

    std::vector<Subpath> ParsePath(
      const std::string_view d
    )
    {
      std::vector<std::string> toks;
      for (std::size_t i = 0; i < d.size();) {
        if (IsCommand(d[i])) {
          toks.emplace_back(1, d[i]);
          ++i;
        } else if (const std::size_t n = MatchNumber(d, i); n > 0) {
          toks.emplace_back(d.substr(i, n));
          i += n;
        } else {
          ++i;
        }
      }
      PathBuilder path;
      std::size_t i = 0;
      char cmd = 0;
      std::optional<UiVecPointD> lastC;
      std::optional<UiVecPointD> lastQ;
      const auto num = [&]() {
        if (i >= toks.size() || !IsWholeNumber(toks[i])) {
          Fail("path data ends or breaks near token " + std::to_string(i));
        }
        return ToNumber(toks[i++]);
      };
      // an arc flag is one character, and the SVG grammar lets the next number follow it with no separator
      const auto flag = [&]() {
        if (i >= toks.size() || (toks[i][0] != '0' && toks[i][0] != '1')) {
          Fail("arc flag expected near token " + std::to_string(i));
        }
        const std::string t = toks[i];
        if (t.size() > 1 && t[1] != '.') {
          toks[i] = t.substr(1);
        } else {
          ++i;
          if (t != "0" && t != "1") {
            Fail("arc flag " + t);
          }
        }
        return t[0] == '1';
      };
      while (i < toks.size()) {
        if (!IsWholeNumber(toks[i])) {
          cmd = toks[i][0];
          ++i;
        } else if (cmd == 0) {
          Fail("path data starts with a number");
        } else if (cmd == 'M' || cmd == 'm') {
          cmd = cmd == 'M' ? 'L' : 'l'; // numbers after a move continue as lines
        } else if (cmd == 'Z' || cmd == 'z') {
          Fail("a number follows a close in path data");
        }
        const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));
        const UiVecPointD base = rel ? path.pos : UiVecPointD{};
        if (c == 'Z') {
          path.Close();
          lastC.reset();
          lastQ.reset();
          continue;
        }
        if (c == 'M') {
          const double x = num();
          const double y = num();
          path.Move({base.x + x, base.y + y});
          lastC.reset();
          lastQ.reset();
          continue;
        }
        if (c == 'L') {
          const double x = num();
          const double y = num();
          path.LineTo({base.x + x, base.y + y});
          lastC.reset();
          lastQ.reset();
        } else if (c == 'H') {
          const double x = (rel ? path.pos.x : 0.0) + num();
          path.LineTo({x, path.pos.y});
          lastC.reset();
          lastQ.reset();
        } else if (c == 'V') {
          const double y = (rel ? path.pos.y : 0.0) + num();
          path.LineTo({path.pos.x, y});
          lastC.reset();
          lastQ.reset();
        } else if (c == 'C' || c == 'S') {
          UiVecPointD c1;
          if (c == 'C') {
            const double x = num();
            const double y = num();
            c1 = {base.x + x, base.y + y};
          } else {
            c1 = lastC ? UiVecPointD{2 * path.pos.x - lastC->x, 2 * path.pos.y - lastC->y} : path.pos;
          }
          const double x2 = num();
          const double y2 = num();
          const UiVecPointD c2{base.x + x2, base.y + y2};
          const double x3 = num();
          const double y3 = num();
          const UiVecPointD p{base.x + x3, base.y + y3};
          Segment s;
          s.kind = 'C';
          s.p[0] = path.pos;
          s.p[1] = c1;
          s.p[2] = c2;
          s.p[3] = p;
          s.count = 4;
          path.cur.push_back(s);
          path.pos = p;
          lastC = c2;
          lastQ.reset();
        } else if (c == 'Q' || c == 'T') {
          UiVecPointD q;
          if (c == 'Q') {
            const double x = num();
            const double y = num();
            q = {base.x + x, base.y + y};
          } else {
            q = lastQ ? UiVecPointD{2 * path.pos.x - lastQ->x, 2 * path.pos.y - lastQ->y} : path.pos;
          }
          const double x2 = num();
          const double y2 = num();
          const UiVecPointD p{base.x + x2, base.y + y2};
          Segment s;
          s.kind = 'Q';
          s.p[0] = path.pos;
          s.p[1] = q;
          s.p[2] = p;
          s.count = 3;
          path.cur.push_back(s);
          path.pos = p;
          lastC.reset();
          lastQ = q;
        } else if (c == 'A') {
          const double rx = num();
          const double ry = num();
          const double rotation = num();
          const bool large = flag();
          const bool sweep = flag();
          const double x = num();
          const double y = num();
          path.ArcTo(rx, ry, rotation, large, sweep, {base.x + x, base.y + y});
          lastC.reset();
          lastQ.reset();
        } else {
          Fail(std::string("path command ") + cmd + " is not supported");
        }
      }
      return path.Finish();
    }

    std::vector<Subpath> EllipsePath(
      const double cx,
      const double cy,
      const double rx,
      const double ry
    )
    {
      PathBuilder path;
      path.Move({cx + rx, cy});
      path.ArcTo(rx, ry, 0.0, true, false, {cx - rx, cy});
      path.ArcTo(rx, ry, 0.0, true, false, {cx + rx, cy});
      path.Close();
      return path.Finish();
    }

    std::vector<Subpath> RectPath(
      const double x,
      const double y,
      const double w,
      const double h,
      double rx,
      double ry
    )
    {
      PathBuilder path;
      if (rx <= 0 && ry <= 0) {
        path.Move({x, y});
        path.LineTo({x + w, y});
        path.LineTo({x + w, y + h});
        path.LineTo({x, y + h});
        path.Close();
        return path.Finish();
      }
      const double rx0 = rx;
      rx = std::min(rx != 0.0 ? rx : ry, w / 2);
      ry = std::min(ry != 0.0 ? ry : rx0, h / 2);
      path.Move({x + rx, y});
      path.LineTo({x + w - rx, y});
      path.ArcTo(rx, ry, 0.0, false, true, {x + w, y + ry});
      path.LineTo({x + w, y + h - ry});
      path.ArcTo(rx, ry, 0.0, false, true, {x + w - rx, y + h});
      path.LineTo({x + rx, y + h});
      path.ArcTo(rx, ry, 0.0, false, true, {x, y + h - ry});
      path.LineTo({x, y + ry});
      path.ArcTo(rx, ry, 0.0, false, true, {x + rx, y});
      path.Close();
      return path.Finish();
    }

    std::vector<Subpath> PointsPath(
      const std::string_view text,
      const bool close
    )
    {
      const std::vector<double> v = Numbers(text);
      if (v.size() < 4) {
        return {};
      }
      PathBuilder path;
      path.Move({v[0], v[1]});
      for (std::size_t k = 2; k + 1 < v.size(); k += 2) {
        path.LineTo({v[k], v[k + 1]});
      }
      if (close) {
        path.Close();
      }
      return path.Finish();
    }

    // ------------------------------------------------------------------------------------------ quadratics

    UiVecPointD Mid(
      const UiVecPointD a,
      const UiVecPointD b
    )
    {
      return {(a.x + b.x) / 2.0, (a.y + b.y) / 2.0};
    }

    void CubicToQuads(
      const UiVecPointD p0,
      const UiVecPointD p1,
      const UiVecPointD p2,
      const UiVecPointD p3,
      const double tol,
      const int depth,
      std::vector<UiVecQuadD>& out
    )
    {
      const UiVecPointD q{(3 * (p1.x + p2.x) - p0.x - p3.x) / 4.0, (3 * (p1.y + p2.y) - p0.y - p3.y) / 4.0};
      // the error of that quadratic is bounded by sqrt(3)/36 * |p3 - 3p2 + 3p1 - p0|
      const double ex = p3.x - 3 * p2.x + 3 * p1.x - p0.x;
      const double ey = p3.y - 3 * p2.y + 3 * p1.y - p0.y;
      if (depth >= 10 || std::sqrt(ex * ex + ey * ey) * std::sqrt(3.0) / 36.0 <= tol) {
        out.push_back({{p0, q, p3}});
        return;
      }
      const UiVecPointD a = Mid(p0, p1);
      const UiVecPointD b = Mid(p1, p2);
      const UiVecPointD c = Mid(p2, p3);
      const UiVecPointD d = Mid(a, b);
      const UiVecPointD e = Mid(b, c);
      const UiVecPointD m = Mid(d, e);
      CubicToQuads(p0, a, d, m, tol, depth + 1, out);
      CubicToQuads(m, e, c, p3, tol, depth + 1, out);
    }

    std::vector<UiVecQuadD> ToQuads(
      const std::span<const Subpath> subpaths,
      const Matrix& m,
      const double tol
    )
    {
      std::vector<UiVecQuadD> out;
      for (const Subpath& sp : subpaths) {
        for (const Segment& s : sp) {
          UiVecPointD pts[4];
          for (int k = 0; k < s.count; ++k) {
            pts[k] = Apply(m, s.p[k]);
          }
          if (s.kind == 'L') {
            out.push_back({{pts[0], Mid(pts[0], pts[1]), pts[1]}});
          } else if (s.kind == 'Q') {
            out.push_back({{pts[0], pts[1], pts[2]}});
          } else {
            CubicToQuads(pts[0], pts[1], pts[2], pts[3], tol, 0, out);
          }
        }
      }
      return out;
    }

    // ------------------------------------------------------------------------------------------ dashes

    std::pair<UiVecQuadD, UiVecQuadD> SplitQuad(
      const UiVecQuadD& q,
      const double t
    )
    {
      const auto [x0, y0] = q.p[0];
      const auto [x1, y1] = q.p[1];
      const auto [x2, y2] = q.p[2];
      const double ax = x0 + (x1 - x0) * t;
      const double ay = y0 + (y1 - y0) * t;
      const double bx = x1 + (x2 - x1) * t;
      const double by = y1 + (y2 - y1) * t;
      const double mx = ax + (bx - ax) * t;
      const double my = ay + (by - ay) * t;
      return {UiVecQuadD{{{x0, y0}, {ax, ay}, {mx, my}}}, UiVecQuadD{{{mx, my}, {bx, by}, {x2, y2}}}};
    }

    UiVecPointD QuadPoint(
      const UiVecQuadD& q,
      const double t
    )
    {
      const double u = 1.0 - t;
      return {
        u * u * q.p[0].x + 2 * u * t * q.p[1].x + t * t * q.p[2].x,
        u * u * q.p[0].y + 2 * u * t * q.p[1].y + t * t * q.p[2].y
      };
    }

    std::vector<double> QuadLengths(
      const UiVecQuadD& q,
      const int steps = 16
    )
    {
      std::vector<double> out{0.0};
      double total = 0.0;
      UiVecPointD prev = q.p[0];
      for (int i = 1; i <= steps; ++i) {
        const UiVecPointD p = QuadPoint(q, static_cast<double>(i) / steps);
        total += std::sqrt((p.x - prev.x) * (p.x - prev.x) + (p.y - prev.y) * (p.y - prev.y));
        out.push_back(total);
        prev = p;
      }
      return out;
    }

    double TAt(
      const std::vector<double>& lengths,
      const double d
    )
    {
      const int steps = static_cast<int>(lengths.size()) - 1;
      for (int i = 1; i <= steps; ++i) {
        if (lengths[i] >= d) {
          const double span = lengths[i] - lengths[i - 1];
          const double f = span > 0 ? (d - lengths[i - 1]) / span : 0.0;
          return (i - 1 + f) / steps;
        }
      }
      return 1.0;
    }

    std::vector<UiVecQuadD> DashQuads(
      const std::vector<std::vector<UiVecQuadD>>& runs,
      std::vector<double> pattern,
      const double offset
    )
    {
      if (pattern.size() % 2 != 0) {
        const std::vector<double> once = pattern;
        pattern.insert(pattern.end(), once.begin(), once.end()); // an odd list repeats to make it even (SVG)
      }
      double period = 0.0;
      bool negative = false;
      for (const double v : pattern) {
        period += v;
        negative = negative || v < 0;
      }
      std::vector<UiVecQuadD> out;
      if (period <= 0 || negative) {
        for (const auto& run : runs) {
          out.insert(out.end(), run.begin(), run.end());
        }
        return out;
      }
      const std::size_t n = pattern.size();
      for (const auto& run : runs) {
        double pos = std::fmod(offset, period);
        if (pos < 0) {
          pos += period; // Python's % takes the divisor's sign
        }
        std::size_t index = 0;
        while (pos >= pattern[index]) {
          pos -= pattern[index];
          index = (index + 1) % n;
        }
        double left = pattern[index] - pos;
        for (const UiVecQuadD& q : run) {
          const std::vector<double> lengths = QuadLengths(q);
          const double total = lengths.back();
          double start = 0.0;
          while (start < total) {
            const double end = std::min(total, start + left);
            if (index % 2 == 0 && end > start) {
              const double t0 = TAt(lengths, start);
              const double t1 = TAt(lengths, end);
              UiVecQuadD piece = SplitQuad(q, t0).second;
              if (t0 < 1.0) {
                piece = SplitQuad(piece, (t1 - t0) / (1.0 - t0)).first;
              }
              out.push_back(piece);
            }
            left -= end - start;
            start = end;
            if (left <= 1e-9) {
              index = (index + 1) % n;
              left = pattern[index];
            }
          }
        }
      }
      return out;
    }

    bool CloseTo(
      const double a,
      const double b
    )
    {
      // Python's math.isclose(a, b, rel_tol=1e-9, abs_tol=1e-9)
      return std::fabs(a - b) <= std::max(1e-9 * std::max(std::fabs(a), std::fabs(b)), 1e-9);
    }

    bool CloseTo(
      const UiVecPointD a,
      const UiVecPointD b
    )
    {
      return CloseTo(a.x, b.x) && CloseTo(a.y, b.y);
    }

    /**
     * A flat- or square-ended stroke's quadratics with an end marker (all three points at the end) before and after
     * each open run of joined segments; a run ending where it starts is closed and gets none.
     */
    std::vector<UiVecQuadD> WithEndMarkers(
      const std::vector<UiVecQuadD>& quads
    )
    {
      std::vector<UiVecQuadD> out;
      std::size_t start = 0;
      for (std::size_t i = 1; i <= quads.size(); ++i) {
        if (i < quads.size() && CloseTo(quads[i - 1].p[2], quads[i].p[0])) {
          continue;
        }
        const UiVecPointD a = quads[start].p[0];
        const UiVecPointD b = quads[i - 1].p[2];
        const bool closed = CloseTo(b, a);
        if (!closed) {
          out.push_back({{a, a, a}});
        }
        out.insert(
          out.end(), quads.begin() + static_cast<std::ptrdiff_t>(start), quads.begin() + static_cast<std::ptrdiff_t>(i)
        );
        if (!closed) {
          out.push_back({{b, b, b}});
        }
        start = i;
      }
      return out;
    }

    // ------------------------------------------------------------------------------------------ the document

    bool IsPainted(
      const std::string_view tag
    )
    {
      return tag == "path" || tag == "circle" || tag == "ellipse" || tag == "rect" || tag == "line" ||
        tag == "polygon" || tag == "polyline";
    }

    bool IsIgnored(
      const std::string_view tag
    )
    {
      return tag == "title" || tag == "desc" || tag == "metadata" || tag == "defs" || tag == "linearGradient" ||
        tag == "stop" || tag == "clipPath" || tag == "pattern";
    }

    bool IsStyleKey(
      const std::string_view key
    )
    {
      static constexpr std::string_view kKeys[] = {
        "fill",
        "stroke",
        "stroke-width",
        "opacity",
        "fill-opacity",
        "stroke-opacity",
        "fill-rule",
        "stroke-linecap",
        "stroke-linejoin",
        "color",
        "stroke-dasharray",
        "stroke-dashoffset",
        "paint-order",
        "filter",
        "clip-path",
        "clip-rule",
      };
      return std::find(std::begin(kKeys), std::end(kKeys), key) != std::end(kKeys);
    }

    /**
     * What an element hands down: its style keys, the opacity multiplied in from above, blur and opacity group.
     */
    struct Style
    {
      std::map<std::string, std::string, std::less<>> keys;
      double opacityMul = 1.0;
      std::optional<double> blur;
      std::optional<std::pair<std::uint32_t, double>> group;
      /**
       * the clip outline in force (its number and bounds): what is drawn under it shows only inside it
       */
      std::optional<std::pair<std::uint32_t, std::array<double, 4>>> clip;

      [[nodiscard]] const std::string* Get(
        const std::string_view key
      ) const
      {
        const auto it = keys.find(key);
        return it == keys.end() ? nullptr : &it->second;
      }
      [[nodiscard]] std::string GetOr(
        const std::string_view key,
        const std::string_view fallback
      ) const
      {
        const std::string* v = Get(key);
        return v ? *v : std::string(fallback);
      }
    };

    Style StyleOf(
      const Element& el,
      const Style& inherited
    )
    {
      Style st = inherited;
      // opacity is not inherited: it multiplies down instead
      const std::string* opacity = inherited.Get("opacity");
      st.opacityMul = inherited.opacityMul * (opacity ? ToNumber(*opacity) : 1.0);
      st.keys.erase("opacity");
      std::vector<std::pair<std::string, std::string>> attrs;
      std::string styleText;
      for (const auto& [k, v] : el.attributes) {
        if (k == "style") {
          styleText = v;
        } else {
          attrs.emplace_back(k, v);
        }
      }
      // the style attribute's entries take over the attributes of the same name
      std::size_t at = 0;
      while (at <= styleText.size()) {
        const std::size_t semi = std::min(styleText.find(';', at), styleText.size());
        const std::string_view part = std::string_view(styleText).substr(at, semi - at);
        if (const std::size_t colon = part.find(':'); colon != std::string_view::npos) {
          const std::string key(Trim(part.substr(0, colon)));
          const std::string value(Trim(part.substr(colon + 1)));
          bool replaced = false;
          for (auto& [k, v] : attrs) {
            if (k == key) {
              v = value;
              replaced = true;
            }
          }
          if (!replaced) {
            attrs.emplace_back(key, value);
          }
        }
        at = semi + 1;
      }
      for (const auto& [k, v] : attrs) {
        if (IsStyleKey(k)) {
          st.keys[k] = v;
        }
      }
      return st;
    }

    double Fraction(
      const std::string& text
    )
    {
      return ToNumber(RStrip(text, "%")) / (std::string_view(text).ends_with("%") ? 100.0 : 1.0);
    }

    struct Gradient
    {
      std::vector<std::pair<double, std::uint32_t>> stops;
      double v[4] = {};
      std::string units;
      std::string refused; // why it can't be drawn, said only where something is painted with it
    };

    void CollectGradients(
      const Element& el,
      std::map<std::string, Gradient, std::less<>>& gradients
    )
    {
      if (el.tag == "linearGradient") {
        std::vector<const Element*> stops;
        for (const auto& child : el.children) {
          if (child->tag == "stop") {
            stops.push_back(child.get());
          }
        }
        if (stops.size() < 2 || stops.size() > kUiVecMaxStops) {
          Gradient g;
          g.refused = "gradient " + el.GetOr("id", "") + " has " + std::to_string(stops.size()) + " stops, 2 to " +
            std::to_string(kUiVecMaxStops) + " are supported";
          gradients[el.GetOr("id", "")] = std::move(g);
          for (const auto& child : el.children) {
            CollectGradients(*child, gradients);
          }
          return;
        }
        Gradient g;
        double last = 0.0;
        for (const Element* s : stops) {
          const std::string* stopColor = s->Get("stop-color");
          const std::uint32_t col = ParseColor(stopColor && !stopColor->empty() ? *stopColor : "#000");
          const double op = ToNumber(s->GetOr("stop-opacity", "1"));
          const std::string off = s->GetOr("offset", "0");
          // an offset below the one before takes that one (SVG)
          last = std::max(last, std::min(1.0, std::max(0.0, Fraction(off))));
          g.stops.emplace_back(last, WithAlpha(col, op));
        }
        g.units = el.GetOr("gradientUnits", "objectBoundingBox");
        g.v[0] = Fraction(el.GetOr("x1", "0"));
        g.v[1] = Fraction(el.GetOr("y1", "0"));
        g.v[2] = Fraction(el.GetOr("x2", "1"));
        g.v[3] = Fraction(el.GetOr("y2", "0"));
        gradients[el.GetOr("id", "")] = std::move(g);
      }
      for (const auto& child : el.children) {
        CollectGradients(*child, gradients);
      }
    }

    /**
     * A pattern drawn as horizontal stripes: `height` tall every `period`, the first starting at `start`.
     */
    struct Stripes
    {
      double period = 0.0;
      double height = 0.0;
      double start = 0.0;
      std::uint32_t colour = 0u;
    };

    bool HasValue(
      const Element& el,
      const std::string_view key
    )
    {
      const std::string* v = el.Get(key);
      return v != nullptr && !v->empty();
    }

    /**
     * Patterns (only one rect across the whole tile: stripes) and clip paths by id, in document order.
     */
    void CollectDefs(
      const Element& el,
      std::map<std::string, Stripes, std::less<>>& patterns,
      std::map<std::string, const Element*, std::less<>>& clips
    )
    {
      if (el.tag == "pattern") {
        const std::string id = el.GetOr("id", "");
        if (
          el.GetOr("patternUnits", "") != "userSpaceOnUse" || HasValue(el, "patternTransform") ||
          HasValue(el, "viewBox")
        ) {
          Fail("pattern " + id + ": only userSpaceOnUse tiles without a transform are supported");
        }
        const double tileW = ToNumber(el.GetOr("width", "0"));
        const double tileH = ToNumber(el.GetOr("height", "0"));
        std::vector<const Element*> kids;
        for (const auto& child : el.children) {
          if (child->tag != "title" && child->tag != "desc") {
            kids.push_back(child.get());
          }
        }
        const Element* r = kids.size() == 1u && kids[0]->tag == "rect" ? kids[0] : nullptr;
        const Style rst = r != nullptr ? StyleOf(*r, Style{}) : Style{};
        if (
          r == nullptr || tileW <= 0 || tileH <= 0 || HasValue(*r, "transform") || rst.GetOr("stroke", "none") != "none"
        ) {
          Fail("pattern " + id + ": only one unstroked rect in a tile is supported");
        }
        const double rx = ToNumber(r->GetOr("x", "0"));
        const double ry = ToNumber(r->GetOr("y", "0"));
        const double rw = ToNumber(r->GetOr("width", "0"));
        const double rh = ToNumber(r->GetOr("height", "0"));
        if (rx > 0 || rx + rw < tileW) {
          Fail("pattern " + id + ": its rect must cross the whole tile (stripes)");
        }
        const double top = std::max(ry, 0.0);
        const double bottom = std::min(ry + rh, tileH);
        const std::string* op = rst.Get("opacity");
        const std::string* fillOp = rst.Get("fill-opacity");
        const double alpha = (op ? ToNumber(*op) : 1.0) * (fillOp ? ToNumber(*fillOp) : 1.0);
        Stripes stripes;
        stripes.period = tileH;
        stripes.height = std::max(0.0, bottom - top);
        stripes.start = ToNumber(el.GetOr("y", "0")) + top;
        stripes.colour = WithAlpha(ParseColor(rst.GetOr("fill", "#000")), alpha);
        patterns[id] = stripes;
      } else if (el.tag == "clipPath") {
        clips[el.GetOr("id", "")] = &el;
      }
      for (const auto& child : el.children) {
        CollectDefs(*child, patterns, clips);
      }
    }

    class Compiler
    {
    public:
      Compiler(
        const double tolerance
      )
        : mTolerance(tolerance)
      {}

      UiVecCompiled Run(
        const Element& root,
        const double* const target
      )
      {
        if (root.tag != "svg") {
          Fail("the root element is " + root.tag + ", not svg");
        }
        const std::vector<double> vb = Numbers(root.GetOr("viewBox", ""));
        if (vb.size() == 4) {
          std::copy(vb.begin(), vb.end(), mOut.viewBox);
        } else {
          const auto size = [&](const std::string_view key) {
            const std::string_view v = RStrip(root.GetOr(key, "0"), "px");
            return v.empty() ? 0.0 : ToNumber(v);
          };
          const double w = size("width");
          const double h = size("height");
          if (w == 0.0 || h == 0.0) {
            Fail("no viewBox and no width and height");
          }
          mOut.viewBox[0] = 0.0;
          mOut.viewBox[1] = 0.0;
          mOut.viewBox[2] = w;
          mOut.viewBox[3] = h;
        }
        CollectGradients(root, mGradients);
        CollectDefs(root, mPatterns, mClips);
        // a target: the view box stretched onto it, in its units
        Matrix start = kIdentity;
        if (target != nullptr) {
          const double sx = target[2] / mOut.viewBox[2];
          const double sy = target[3] / mOut.viewBox[3];
          // a document keeping its aspect (SVG's default) is scaled evenly to fit (meet) and placed by its
          // alignment; one that would fill and crop the target (slice) only when the aspects already agree
          const std::string aspect(Trim(root.GetOr("preserveAspectRatio", "xMidYMid meet")));
          start = {sx, 0.0, 0.0, sy, target[0] - mOut.viewBox[0] * sx, target[1] - mOut.viewBox[1] * sy};
          if (!aspect.starts_with("none") && std::fabs(sx - sy) > 0.01 * std::max(sx, sy)) {
            if (aspect.find("slice") != std::string::npos) {
              Fail("its view box doesn't have the target's aspect and it slices");
            }
            const double s = std::min(sx, sy);
            const auto place = [&aspect](const std::string_view axis, const double spare) {
              // "xMid", "xMax", "xMin" (and y): where the spare room goes
              const std::size_t at = aspect.find(axis);
              if (at == std::string::npos) {
                return spare / 2.0;
              }
              const std::string_view rest = std::string_view(aspect).substr(at + axis.size());
              return rest.starts_with("Max") ? spare : rest.starts_with("Min") ? 0.0 : spare / 2.0;
            };
            const double dx = place("x", target[2] - mOut.viewBox[2] * s);
            const double dy = place("Y", target[3] - mOut.viewBox[3] * s);
            start = {s, 0.0, 0.0, s, target[0] + dx - mOut.viewBox[0] * s, target[1] + dy - mOut.viewBox[1] * s};
          }
          std::copy(target, target + 4, mOut.viewBox);
        }
        Walk(root, start, Style{});
        return std::move(mOut);
      }

    private:
      std::uint32_t PaintFor(
        const std::string_view raw,
        const double opacity,
        const std::string* color,
        const double bounds[4],
        const Matrix& m
      )
      {
        const std::string_view value = Trim(raw);
        UiVecCompiledPaint paint;
        paint.opacity = opacity;
        if (value.starts_with("url(")) {
          const std::string_view id = Strip(value.substr(4), ")# ");
          if (const auto pattern = mPatterns.find(id); pattern != mPatterns.end()) {
            if (m[1] != 0.0 || m[2] != 0.0 || m[3] <= 0.0) {
              Fail("pattern " + std::string(id) + " under a rotation or flip is not supported");
            }
            const Stripes& stripes = pattern->second;
            paint.kind = UiVecPaintKind::Stripes;
            paint.color0 = stripes.colour;
            paint.ends[0] = stripes.period * m[3];
            paint.ends[1] = stripes.height * m[3];
            paint.ends[2] = stripes.start * m[3] + m[5];
            mOut.paints.push_back(std::move(paint));
            return static_cast<std::uint32_t>(mOut.paints.size() - 1);
          }
          const auto it = mGradients.find(id);
          if (it == mGradients.end()) {
            Fail("gradient " + std::string(id) + " not found");
          }
          const Gradient& g = it->second;
          if (!g.refused.empty()) {
            Fail(g.refused);
          }
          paint.kind = UiVecPaintKind::Linear;
          paint.color0 = g.stops.front().second;
          paint.color1 = g.stops.back().second;
          std::copy(std::begin(g.v), std::end(g.v), paint.ends);
          if (g.units == "objectBoundingBox") {
            const double x0 = bounds[0];
            const double y0 = bounds[1];
            const double x1 = bounds[2];
            const double y1 = bounds[3];
            paint.ends[0] = x0 + g.v[0] * (x1 - x0);
            paint.ends[1] = y0 + g.v[1] * (y1 - y0);
            paint.ends[2] = x0 + g.v[2] * (x1 - x0);
            paint.ends[3] = y0 + g.v[3] * (y1 - y0);
          }
          paint.stops = g.stops;
        } else if (value == "currentColor") {
          if (color && !color->empty()) {
            paint.kind = UiVecPaintKind::Solid;
            paint.color0 = ParseColor(*color);
          } else {
            paint.kind = UiVecPaintKind::Current;
            paint.color0 = 0xff000000u;
          }
        } else {
          paint.kind = UiVecPaintKind::Solid;
          paint.color0 = ParseColor(value);
        }
        mOut.paints.push_back(std::move(paint));
        return static_cast<std::uint32_t>(mOut.paints.size() - 1);
      }

      static void BoundsOf(
        const std::vector<UiVecQuadD>& quads,
        const double pad,
        double out[4]
      )
      {
        double x0 = quads.front().p[0].x;
        double y0 = quads.front().p[0].y;
        double x1 = x0;
        double y1 = y0;
        for (const UiVecQuadD& q : quads) {
          for (const UiVecPointD& p : q.p) {
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
          }
        }
        out[0] = x0 - pad;
        out[1] = y0 - pad;
        out[2] = x1 + pad;
        out[3] = y1 + pad;
      }

      std::vector<Subpath> OutlineOf(
        const Element& el
      )
      {
        const auto f = [&](const std::string_view key) {
          return ToNumber(el.GetOr(key, "0"));
        };
        const std::string& tag = el.tag;
        if (tag == "path") {
          return ParsePath(el.GetOr("d", ""));
        }
        if (tag == "circle") {
          return EllipsePath(f("cx"), f("cy"), f("r"), f("r"));
        }
        if (tag == "ellipse") {
          return EllipsePath(f("cx"), f("cy"), f("rx"), f("ry"));
        }
        if (tag == "rect") {
          return RectPath(f("x"), f("y"), f("width"), f("height"), f("rx"), f("ry"));
        }
        if (tag == "line") {
          PathBuilder path;
          path.Move({f("x1"), f("y1")});
          path.LineTo({f("x2"), f("y2")});
          return path.Finish();
        }
        return PointsPath(el.GetOr("points", ""), tag == "polygon");
      }

      std::vector<UiVecQuadD> ClosedQuads(
        const std::vector<Subpath>& sub,
        const Matrix& m
      )
      {
        std::vector<UiVecQuadD> quads = ToQuads(sub, m, mTolerance);
        // an open subpath is filled as if closed: add the closing line in the outline's units
        for (const Subpath& sp : sub) {
          const UiVecPointD first = Apply(m, sp.front().p[0]);
          const UiVecPointD last = Apply(m, sp.back().Last());
          if (!(first == last)) {
            quads.push_back({{last, {(first.x + last.x) / 2, (first.y + last.y) / 2}, first}});
          }
        }
        return quads;
      }

      /**
       * A clip-path reference: its outline as a clip layer; true when it hides everything.
       */
      bool StartClip(
        const std::string& raw,
        const Matrix& m,
        Style& st
      )
      {
        const std::string_view ref = Trim(raw);
        const std::string id(ref.starts_with("url(") ? Strip(ref.substr(4), ")# ") : std::string_view{});
        const auto found = ref.starts_with("url(") ? mClips.find(id) : mClips.end();
        if (found == mClips.end()) {
          Fail("clip path " + std::string(ref) + " not found");
        }
        if (st.clip) {
          Fail("a clip path inside another is not supported");
        }
        const Element& clip = *found->second;
        if (clip.GetOr("clipPathUnits", "userSpaceOnUse") != "userSpaceOnUse") {
          Fail("clip path " + id + ": only userSpaceOnUse is supported");
        }
        std::vector<const Element*> kids;
        for (const auto& child : clip.children) {
          if (child->tag != "title" && child->tag != "desc") {
            kids.push_back(child.get());
          }
        }
        if (kids.size() != 1u || !IsPainted(kids[0]->tag)) {
          Fail("clip path " + id + ": only one shape is supported");
        }
        const Element& child = *kids[0];
        Matrix cm = m;
        if (const std::string* t = clip.Get("transform")) {
          cm = Mul(cm, ParseTransform(*t));
        }
        if (const std::string* t = child.Get("transform")) {
          cm = Mul(cm, ParseTransform(*t));
        }
        const std::vector<Subpath> sub = OutlineOf(child);
        if (sub.empty()) {
          return true;
        }
        std::string rule = StyleOf(child, Style{}).GetOr("clip-rule", "");
        if (rule.empty()) {
          rule = clip.GetOr("clip-rule", "");
        }
        if (++mClipCount > 0xffffu) {
          Fail("too many clip paths");
        }
        UiVecCompiledLayer layer;
        layer.quads = ClosedQuads(sub, cm);
        BoundsOf(layer.quads, 0.0, layer.bounds);
        layer.kind = Trim(rule) == "evenodd" ? UiVecLayerKind::ClipEvenOdd : UiVecLayerKind::ClipNonZero;
        const auto [group, groupOpacity] = st.group.value_or(std::make_pair(0u, 1.0));
        layer.group = group | (mClipCount << 16);
        layer.groupOpacity = groupOpacity;
        UiVecCompiledPaint none;
        none.color0 = 0u;
        mOut.paints.push_back(std::move(none));
        layer.paint = static_cast<std::uint32_t>(mOut.paints.size() - 1);
        st.clip = std::make_pair(
          mClipCount, std::array<double, 4>{layer.bounds[0], layer.bounds[1], layer.bounds[2], layer.bounds[3]}
        );
        mOut.layers.push_back(std::move(layer));
        return false;
      }

      void Walk(
        const Element& el,
        Matrix m,
        const Style& inherited
      )
      {
        const std::string& tag = el.tag;
        if (IsIgnored(tag)) {
          return;
        }
        if (!IsPainted(tag) && tag != "svg" && tag != "g") {
          Fail("element " + tag + " is not supported");
        }
        Style st = StyleOf(el, inherited);
        if (const std::string* t = el.Get("transform")) {
          m = Mul(m, ParseTransform(*t));
        }
        // filter: blur(s) softens everything under the element by a Gaussian of deviation s (user units); blurs
        // under blurs add up as variances
        if (const auto it = st.keys.find("filter"); it != st.keys.end()) {
          const std::string filter(Trim(it->second));
          st.keys.erase(it);
          if (filter != "none") {
            std::string_view f = filter;
            if (!f.starts_with("blur(") || !f.ends_with(")")) {
              Fail("filter " + filter + " is not supported (only blur(n))");
            }
            std::string_view inner = Trim(f.substr(5, f.size() - 6));
            if (inner.ends_with("px")) {
              inner = Trim(inner.substr(0, inner.size() - 2));
            }
            if (!IsWholeNumber(inner)) {
              Fail("filter " + filter + " is not supported (only blur(n))");
            }
            const double own = ToNumber(inner) * ScaleOf(m);
            const double before = inherited.blur.value_or(0.0);
            st.blur = std::sqrt(before * before + own * own);
          }
        }
        // clip-path: what the element draws shows only inside the clip's outline (not inherited: it is the group's)
        if (const auto it = st.keys.find("clip-path"); it != st.keys.end()) {
          const std::string ref = it->second;
          st.keys.erase(it);
          if (Trim(ref) != "none" && StartClip(ref, m, st)) {
            return;
          }
        }
        if (tag == "svg" || tag == "g") {
          // a group's opacity applies once to what it draws: its layers are put together first (one opacity group;
          // deeper ones multiply into their layers)
          const std::string* opacity = st.Get("opacity");
          const double own = opacity ? ToNumber(*opacity) : 1.0;
          if (own < 1.0 && !st.group) {
            st.group = std::make_pair(++mGroups, own);
            st.keys["opacity"] = "1";
          }
          for (const auto& child : el.children) {
            Walk(*child, m, st);
          }
          return;
        }
        const std::vector<Subpath> sub = OutlineOf(el);
        if (sub.empty()) {
          return;
        }
        const std::string* opacityText = st.Get("opacity");
        const double opacity = st.opacityMul * (opacityText ? ToNumber(*opacityText) : 1.0);
        const std::string* color = st.Get("color");
        std::vector<UiVecQuadD> quads =
          ToQuads(sub, m, mTolerance); // after the transform: the tolerance is in picture units
        const std::string fill = st.GetOr("fill", "#000");
        const auto [opacityGroup, groupOpacity] = st.group.value_or(std::make_pair(0u, 1.0));
        const std::uint32_t group = opacityGroup | (st.clip ? st.clip->first << 16 : 0u);
        // a clipped layer can show only inside its clip: its bounds shrink to the clip's
        const auto clipBounds = [&](double b[4]) {
          if (st.clip) {
            const std::array<double, 4>& c = st.clip->second;
            b[0] = std::max(b[0], c[0]);
            b[1] = std::max(b[1], c[1]);
            b[2] = std::min(b[2], c[2]);
            b[3] = std::min(b[3], c[3]);
          }
        };
        const double blur = st.blur.value_or(0.0);
        // paint-order 'stroke ...' puts the stroke under the fill
        const std::string paintOrder(Trim(st.GetOr("paint-order", "normal")));
        const bool strokeFirst = paintOrder.starts_with("stroke") && (paintOrder.size() == 6 || IsSpace(paintOrder[6]));
        const std::size_t fillAt = mOut.layers.size();
        if (fill != "none") {
          UiVecCompiledLayer layer;
          layer.quads = ClosedQuads(sub, m);
          BoundsOf(layer.quads, 3.0 * blur, layer.bounds);
          layer.kind =
            st.GetOr("fill-rule", "") == "evenodd" ? UiVecLayerKind::FillEvenOdd : UiVecLayerKind::FillNonZero;
          const std::string* fillOpacity = st.Get("fill-opacity");
          layer.paint = PaintFor(fill, opacity * (fillOpacity ? ToNumber(*fillOpacity) : 1.0), color, layer.bounds, m);
          clipBounds(layer.bounds);
          layer.blur = blur;
          layer.group = group;
          layer.groupOpacity = groupOpacity;
          mOut.layers.push_back(std::move(layer));
        }
        const std::string stroke = st.GetOr("stroke", "none");
        if (stroke != "none") {
          UiVecCompiledLayer layer;
          layer.kind = UiVecLayerKind::Stroke;
          layer.halfWidth = ToNumber(RStrip(st.GetOr("stroke-width", "1"), "px")) * ScaleOf(m) / 2.0;
          const std::string dashes = st.GetOr("stroke-dasharray", "none");
          if (dashes != "none" && !dashes.empty()) {
            // lengths are in user units: scaled like the width, cut after the transform
            std::vector<double> pattern = Numbers(dashes);
            for (double& v : pattern) {
              v *= ScaleOf(m);
            }
            const std::vector<double> offsets = Numbers(st.GetOr("stroke-dashoffset", "0"));
            if (offsets.empty()) {
              Fail("stroke-dashoffset has no number");
            }
            const double offset = offsets[0] * ScaleOf(m);
            std::vector<std::vector<UiVecQuadD>> runs;
            for (const Subpath& sp : sub) {
              runs.push_back(ToQuads(std::span<const Subpath>(&sp, 1), m, mTolerance));
            }
            quads = DashQuads(runs, pattern, offset);
            if (quads.empty()) {
              return;
            }
          }
          BoundsOf(quads, layer.halfWidth + 3.0 * blur, layer.bounds);
          const std::string* strokeOpacity = st.Get("stroke-opacity");
          layer.paint =
            PaintFor(stroke, opacity * (strokeOpacity ? ToNumber(*strokeOpacity) : 1.0), color, layer.bounds, m);
          clipBounds(layer.bounds);
          // SVG's default end is flat (butt)
          const std::string cap(Trim(st.GetOr("stroke-linecap", "butt")));
          layer.kind = cap == "round" ? UiVecLayerKind::Stroke
            : cap == "square"         ? UiVecLayerKind::StrokeSquare
                                      : UiVecLayerKind::StrokeButt;
          layer.quads = layer.kind == UiVecLayerKind::Stroke ? std::move(quads) : WithEndMarkers(quads);
          layer.blur = blur;
          layer.group = group;
          layer.groupOpacity = groupOpacity;
          if (strokeFirst && fill != "none") {
            mOut.layers.insert(mOut.layers.begin() + static_cast<std::ptrdiff_t>(fillAt), std::move(layer));
          } else {
            mOut.layers.push_back(std::move(layer));
          }
        }
      }

      double mTolerance;
      UiVecCompiled mOut;
      std::map<std::string, Gradient, std::less<>> mGradients;
      std::map<std::string, Stripes, std::less<>> mPatterns;
      std::map<std::string, const Element*, std::less<>> mClips;
      std::uint32_t mGroups = 0u;
      std::uint32_t mClipCount = 0u;
    };

    std::uint16_t Quantise(
      const double value,
      const double origin,
      const double size
    )
    {
      const long long q = RoundHalfEven((value - (origin - size * 0.5)) / (size * 2.0) * 65535.0);
      if (q < 0 || q > 65535) {
        Fail("a point lies more than half the viewBox outside it");
      }
      return static_cast<std::uint16_t>(q);
    }

    template <class T>
    void Append(
      std::vector<std::uint8_t>& out,
      const T& value
    )
    {
      const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
      out.insert(out.end(), bytes, bytes + sizeof(T));
    }
  } // namespace

  std::expected<UiVecCompiled, std::string> UiVecCompileSvg(
    const std::string_view text,
    const std::string_view name,
    const double tolerance,
    const double* const target
  )
  {
    try {
      XmlReader reader(text);
      const std::unique_ptr<Element> root = reader.Document();
      return Compiler(tolerance).Run(*root, target);
    } catch (const VecError& e) {
      return std::unexpected(std::string(name) + ": " + e.why);
    }
  }

  std::expected<std::vector<std::uint8_t>, std::string> UiVecBuildPack(
    const std::span<const std::pair<std::string, UiVecCompiled>> pictures
  )
  {
    std::vector<std::pair<std::string_view, const UiVecCompiled*>> named;
    for (const auto& [name, picture] : pictures) {
      named.emplace_back(name, &picture);
    }
    return UiVecBuildPack(named);
  }

  std::expected<std::vector<std::uint8_t>, std::string> UiVecBuildPack(
    const std::span<const std::pair<std::string_view, const UiVecCompiled*>> pictures
  )
  {
    std::vector<std::pair<std::string_view, const UiVecCompiled*>> sorted(pictures.begin(), pictures.end());
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
      return a.first < b.first;
    });
    std::vector<UiVecPicture> pics;
    std::vector<UiVecLayer> layers;
    std::vector<UiVecPaint> paints;
    std::vector<UiVecSegment> segments;
    std::string names;
    try {
      for (const auto& [name, pictureRef] : sorted) {
        const UiVecCompiled& picture = *pictureRef;
        UiVecPicture row;
        row.mNameOffset = static_cast<std::uint32_t>(names.size());
        row.mNameHash = UiVecNameHash(name.data(), name.size());
        names += name;
        names += '\0';
        // a picture's paint i is at paintAt[i]: a gradient of over 4 stops takes two records
        std::vector<std::uint32_t> paintAt;
        for (const UiVecCompiledPaint& paint : picture.paints) {
          paintAt.push_back(static_cast<std::uint32_t>(paints.size()));
          // colours 0-1 then 2-3 after the ends; offsets 0-255 a byte each, stop 0 lowest
          std::vector<std::uint32_t> cols;
          std::vector<std::uint32_t> offs;
          for (const auto& [offset, colour] : paint.stops) {
            cols.push_back(colour);
            offs.push_back(static_cast<std::uint32_t>(RoundHalfEven(offset * 255.0)));
          }
          if (cols.empty()) {
            cols = {paint.color0, paint.color1};
            offs = {0u, 255u};
          }
          const std::size_t records = cols.size() > 4u ? 2u : 1u;
          while (cols.size() < 4u * records) {
            cols.push_back(cols.back());
            offs.push_back(255u);
          }
          UiVecPaint out;
          out.mKind = static_cast<std::uint32_t>(paint.kind);
          out.mColor0 = cols[0];
          out.mColor1 = cols[1];
          out.mOpacity = static_cast<float>(paint.opacity);
          out.mFrom[0] = static_cast<float>(paint.ends[0]);
          out.mFrom[1] = static_cast<float>(paint.ends[1]);
          out.mTo[0] = static_cast<float>(paint.ends[2]);
          out.mTo[1] = static_cast<float>(paint.ends[3]);
          out.mColor2 = cols[2];
          out.mColor3 = cols[3];
          out.mStopCount = static_cast<std::uint32_t>(std::max<std::size_t>(paint.stops.size(), 2u));
          out.mOffsets = offs[0] | (offs[1] << 8) | (offs[2] << 16) | (offs[3] << 24);
          paints.push_back(out);
          if (records == 2u) {
            UiVecPaint more;
            more.mKind = static_cast<std::uint32_t>(UiVecPaintKind::Stops);
            more.mColor0 = cols[4];
            more.mColor1 = cols[5];
            more.mColor2 = cols[6];
            more.mColor3 = cols[7];
            more.mOffsets = offs[4] | (offs[5] << 8) | (offs[6] << 16) | (offs[7] << 24);
            paints.push_back(more);
          }
        }
        row.mFirstLayer = static_cast<std::uint32_t>(layers.size());
        for (const UiVecCompiledLayer& layer : picture.layers) {
          UiVecLayer out;
          out.mFirstSegment = static_cast<std::uint32_t>(segments.size());
          for (const UiVecQuadD& q : layer.quads) {
            UiVecSegment s;
            for (int i = 0; i < 6; ++i) {
              const UiVecPointD& p = q.p[i / 2];
              const int axis = i % 2;
              s.mPoints[i] = Quantise(axis == 0 ? p.x : p.y, picture.viewBox[axis], picture.viewBox[2 + axis]);
            }
            segments.push_back(s);
          }
          out.mSegmentCount = static_cast<std::uint32_t>(layer.quads.size());
          out.mKind = static_cast<std::uint32_t>(layer.kind);
          out.mPaint = layer.paint < paintAt.size() ? paintAt[layer.paint] : 0xffffffffu;
          out.mHalfWidth = static_cast<float>(layer.halfWidth);
          out.mBlur = static_cast<float>(layer.blur);
          out.mGroup = layer.group;
          out.mGroupOpacity = static_cast<float>(layer.groupOpacity);
          for (int i = 0; i < 4; ++i) {
            out.mBounds[i] = static_cast<float>(layer.bounds[i]);
          }
          layers.push_back(out);
        }
        for (int i = 0; i < 4; ++i) {
          row.mViewBox[i] = static_cast<float>(picture.viewBox[i]);
        }
        row.mLayerCount = static_cast<std::uint32_t>(picture.layers.size());
        pics.push_back(row);
      }
    } catch (const VecError& e) {
      return std::unexpected(e.why);
    }
    while (names.size() % 4u != 0u) {
      names += '\0';
    }
    UiVecHeader header;
    header.mPictureCount = static_cast<std::uint32_t>(pics.size());
    header.mLayerCount = static_cast<std::uint32_t>(layers.size());
    header.mPaintCount = static_cast<std::uint32_t>(paints.size());
    header.mSegmentCount = static_cast<std::uint32_t>(segments.size());
    header.mNameBytes = static_cast<std::uint32_t>(names.size());
    std::vector<std::uint8_t> out;
    Append(out, header);
    for (const auto& v : pics) {
      Append(out, v);
    }
    for (const auto& v : layers) {
      Append(out, v);
    }
    for (const auto& v : paints) {
      Append(out, v);
    }
    for (const auto& v : segments) {
      Append(out, v);
    }
    out.insert(out.end(), names.begin(), names.end());
    return out;
  }
} // namespace moho
