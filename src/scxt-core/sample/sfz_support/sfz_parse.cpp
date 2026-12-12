/*
 * Shortcircuit XT - a Surge Synth Team product
 *
 * A fully featured creative sampler, available as a standalone
 * and plugin for multiple platforms.
 *
 * Copyright 2019 - 2026, Various authors, as described in the github
 * transaction log.
 *
 * This source file and all other files in the shortcircuit-xt repo outside of
 * `libs/` are licensed under the MIT license, available in the
 * file LICENSE or at https://opensource.org/license/mit.
 *
 * As some dependencies of ShortcircuitXT are released under the GNU General
 * Public License 3, if you distribute a binary of ShortcircuitXT
 * without breaking those dependencies, the combined work must be
 * distributed under GPL3.
 *
 * ShortcircuitXT is inspired by, and shares a small amount of code with,
 * the commercial product Shortcircuit 1 and 2, released by VemberTech
 * in the mid 2000s. The code for Shortcircuit 2 was opensourced in
 * 2020 at the outset of this project.
 *
 * All source for ShortcircuitXT is available at
 * https://github.com/surge-synthesizer/shortcircuit-xt
 */

#include "sfz_parse.h"
#include "infrastructure/filesystem_casesupport.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <map>
#include <string_view>
#include <system_error>

namespace scxt::sfz_support
{

namespace
{
bool readWholeFile(const fs::path &f, std::string &into)
{
    std::ifstream ifs;
    ifs.open(f);
    if (!ifs.is_open())
        return false;
    std::ostringstream sstr;
    sstr << ifs.rdbuf();
    into = sstr.str();
    return true;
}

fs::path canonicalOrNormal(const fs::path &f)
{
    std::error_code ec;
    auto c = fs::weakly_canonical(f, ec);
    return ec ? f.lexically_normal() : c;
}

// Updates the running block-comment flag for one line. Only `/*`, `*/` and
// `//` count, so `sample=foo/bar.wav` doesn't truncate the scan.
bool advanceCommentState(std::string_view line, bool inBlock)
{
    for (size_t i = 0; i < line.size(); ++i)
    {
        auto next = (i + 1 < line.size()) ? line[i + 1] : '\0';
        if (inBlock)
        {
            if (line[i] == '*' && next == '/')
            {
                inBlock = false;
                ++i;
            }
        }
        else if (line[i] == '/' && next == '*')
        {
            inBlock = true;
            ++i;
        }
        else if (line[i] == '/' && next == '/')
        {
            return inBlock;
        }
    }
    return inBlock;
}

bool isDefineNameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// Matches a leading `#word`, lower-casing the word and handing back the
// remainder of the line. Leading whitespace is allowed.
bool matchHashDirective(std::string_view line, std::string &directive, std::string_view &rest)
{
    size_t i{0};
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    if (i >= line.size() || line[i] != '#')
        return false;
    ++i;
    directive.clear();
    while (i < line.size() &&
           ((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z')))
    {
        auto c = line[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        directive += c;
        ++i;
    }
    rest = line.substr(i);
    return !directive.empty();
}

// `rest` is everything after `#include`. Prefer the quoted form; fall back to
// the trimmed remainder since some files in the wild omit the quotes.
bool extractIncludePath(std::string_view rest, std::string &path)
{
    auto q = rest.find('"');
    if (q != std::string_view::npos)
    {
        auto e = rest.find('"', q + 1);
        if (e == std::string_view::npos)
            return false;
        path = std::string(rest.substr(q + 1, e - q - 1));
    }
    else
    {
        size_t b{0};
        while (b < rest.size() && (rest[b] == ' ' || rest[b] == '\t'))
            ++b;
        auto e = rest.size();
        while (e > b && (rest[e - 1] == ' ' || rest[e - 1] == '\t' || rest[e - 1] == '\r' ||
                         rest[e - 1] == '\n'))
            --e;
        path = std::string(rest.substr(b, e - b));
    }
    return !path.empty();
}

// as in `<master> master_label=Piano #include "piano.sfz"`, outside comments
size_t findInlineDirective(std::string_view line, bool inBlock)
{
    std::string directive;
    std::string_view rest;
    for (size_t i = 0; i < line.size(); ++i)
    {
        auto next = (i + 1 < line.size()) ? line[i + 1] : '\0';
        if (inBlock)
        {
            if (line[i] == '*' && next == '/')
            {
                inBlock = false;
                ++i;
            }
        }
        else if (line[i] == '/' && next == '*')
        {
            inBlock = true;
            ++i;
        }
        else if (line[i] == '/' && next == '/')
        {
            return std::string_view::npos;
        }
        else if (line[i] == '#' && i > 0 && (line[i - 1] == ' ' || line[i - 1] == '\t') &&
                 matchHashDirective(line.substr(i), directive, rest) &&
                 (directive == "include" || directive == "define"))
        {
            return i;
        }
    }
    return std::string_view::npos;
}

struct IncludeExpander
{
    fs::path rootDir;
    const std::function<void(const std::string &)> &onError;
    // Files currently being expanded. A stack rather than a visited-set: a
    // diamond include is legal and must expand twice; only a cycle is an error.
    std::vector<fs::path> stack;
    int fileCount{0};
    // `$name` to its text, in expansion order, so a define made in an included
    // file is live in the rest of the file that included it
    std::map<std::string, std::string> defines;

    void expand(const std::string &contents, const fs::path &includingDir, std::string &out);
    void expandFile(const fs::path &file, std::string &out);
    void addDefine(std::string_view rest);
    void substitute(std::string_view in, std::string &out);
    bool emitLine(std::string_view line, bool inBlock, std::string &out);
};

// `rest` is everything after `#define`, so ` $NAME value` up to end of line.
void IncludeExpander::addDefine(std::string_view rest)
{
    size_t i{0};
    while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t'))
        ++i;
    auto nameAt = i;
    if (i < rest.size() && rest[i] == '$')
        ++i;
    while (i < rest.size() && isDefineNameChar(rest[i]))
        ++i;
    if (i < nameAt + 2 || rest[nameAt] != '$')
    {
        onError("Malformed #define; expected '#define $name value'");
        return;
    }
    auto name = std::string(rest.substr(nameAt, i - nameAt));

    while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t'))
        ++i;
    auto value = rest.substr(i);
    if (auto c = value.find("//"); c != std::string_view::npos)
        value = value.substr(0, c);
    auto e = value.size();
    while (e > 0 && (value[e - 1] == ' ' || value[e - 1] == '\t' || value[e - 1] == '\r' ||
                     value[e - 1] == '\n'))
        --e;
    if (e == 0)
    {
        onError("Malformed #define of '" + name + "'; no value given");
        return;
    }
    defines[name] = std::string(value.substr(0, e));
}

// Replaces each `$name` with its define. Longest defined name wins, so a
// library can have both `$HAT` and `$HATCV`.
void IncludeExpander::substitute(std::string_view in, std::string &out)
{
    size_t pos{0};
    while (pos < in.size())
    {
        auto d = in.find('$', pos);
        if (d == std::string_view::npos)
            break;
        out += in.substr(pos, d - pos);

        auto e = d + 1;
        while (e < in.size() && isDefineNameChar(in[e]))
            ++e;

        auto len = e - d;
        while (len > 1)
        {
            auto it = defines.find(std::string(in.substr(d, len)));
            if (it != defines.end())
            {
                out += it->second;
                break;
            }
            --len;
        }
        if (len > 1)
        {
            pos = d + len;
        }
        else
        {
            if (e > d + 1)
                onError("Undefined variable '" + std::string(in.substr(d, e - d)) + "'");
            out += '$';
            pos = d + 1;
        }
    }
    out += in.substr(pos);
}

// Emits one line, substituting defines in the code and copying comments
// through untouched, and hands back the block-comment state at end of line.
bool IncludeExpander::emitLine(std::string_view line, bool inBlock, std::string &out)
{
    size_t start{0};
    for (size_t i = 0; i < line.size(); ++i)
    {
        auto next = (i + 1 < line.size()) ? line[i + 1] : '\0';
        if (inBlock)
        {
            if (line[i] == '*' && next == '/')
            {
                out += line.substr(start, i + 2 - start);
                start = i + 2;
                inBlock = false;
                ++i;
            }
        }
        else if (line[i] == '/' && next == '*')
        {
            substitute(line.substr(start, i - start), out);
            start = i;
            inBlock = true;
            ++i;
        }
        else if (line[i] == '/' && next == '/')
        {
            substitute(line.substr(start, i - start), out);
            out += line.substr(i);
            return false;
        }
    }
    if (inBlock)
        out += line.substr(start);
    else
        substitute(line.substr(start), out);
    return inBlock;
}

void IncludeExpander::expandFile(const fs::path &file, std::string &out)
{
    auto canon = canonicalOrNormal(file);
    if (std::find(stack.begin(), stack.end(), canon) != stack.end())
    {
        onError("Recursive #include of '" + file.u8string() + "' ignored");
        return;
    }
    if ((int)stack.size() >= SFZParser::maxIncludeDepth)
    {
        onError("#include nested deeper than " + std::to_string(SFZParser::maxIncludeDepth) +
                " at '" + file.u8string() + "'; ignored");
        return;
    }
    if (fileCount >= SFZParser::maxIncludeFiles)
    {
        onError("#include expanded more than " + std::to_string(SFZParser::maxIncludeFiles) +
                " files; ignoring '" + file.u8string() + "'");
        return;
    }

    std::string contents;
    if (!readWholeFile(file, contents))
    {
        onError("Unable to read #include '" + file.u8string() + "'");
        return;
    }

    fileCount++;
    stack.push_back(canon);
    expand(contents, file.parent_path(), out);
    stack.pop_back();
}

void IncludeExpander::expand(const std::string &contents, const fs::path &includingDir,
                             std::string &out)
{
    const auto n = contents.size();
    bool inBlockComment{false};
    size_t pos{0};
    std::string directive;
    std::string_view rest;

    while (pos < n)
    {
        auto eol = contents.find('\n', pos);
        auto lineEnd = (eol == std::string::npos) ? n : eol + 1;
        auto line = std::string_view(contents).substr(pos, lineEnd - pos);
        pos = lineEnd;

        while (!line.empty())
        {
            // The directive is live only if the line *started* outside a comment
            if (inBlockComment || !matchHashDirective(line, directive, rest))
            {
                auto at = findInlineDirective(line, inBlockComment);
                if (at == std::string_view::npos)
                {
                    inBlockComment = emitLine(line, inBlockComment, out);
                    break;
                }
                // the text before ends its value, as sfizz does
                inBlockComment = emitLine(line.substr(0, at), inBlockComment, out);
                out += '\n';
                line = line.substr(at);
                matchHashDirective(line, directive, rest);
            }

            std::string_view afterInclude;
            if (directive == "include")
            {
                // text after the closing quote is parsed on, as sfizz does
                if (auto q = rest.find('"'); q != std::string_view::npos)
                    if (auto e = rest.find('"', q + 1); e != std::string_view::npos)
                        afterInclude = rest.substr(e + 1);
                if (afterInclude.empty())
                    inBlockComment = advanceCommentState(line, inBlockComment);

                std::string expandedRest;
                substitute(rest.substr(0, rest.size() - afterInclude.size()), expandedRest);
                std::string raw;
                if (!extractIncludePath(expandedRest, raw))
                {
                    onError("Malformed #include directive");
                }
                else
                {
                    // fs handles '/' everywhere, including on windows
                    std::replace(raw.begin(), raw.end(), '\\', '/');
                    auto rel = fs::path{raw};
                    // ARIA resolves against the top level file; fall back to the
                    // including file's own directory so both conventions work.
                    auto cand =
                        infrastructure::caseInsensitiveResolve((rootDir / rel).lexically_normal());
                    if (!cand)
                        cand = infrastructure::caseInsensitiveResolve(
                            (includingDir / rel).lexically_normal());

                    if (cand)
                        expandFile(*cand, out);
                    else
                        onError("Unable to resolve #include \"" + raw + "\"");
                }
            }
            else
            {
                // advance the flag so a trailing `/*` on the directive carries over
                inBlockComment = advanceCommentState(line, inBlockComment);
                if (directive == "define")
                {
                    addDefine(rest);
                }
                else
                {
                    // recognized here purely so the tokenizer never sees the '#' and
                    // reports it as a syntax error
                    onError("Unsupported directive '#" + directive + "' ignored");
                }
            }
            out += '\n';
            line = afterInclude;
        }
    }
}
} // namespace

SFZParser::document_t SFZParser::parse(const std::string &s)
{
    enum ParseState
    {
        NOTHING,
        IN_SLCOM,
        IN_MLCOM,
        IN_REGION,
    } state{NOTHING};

    document_t res;

    auto lookAheadForOpcode = [&](auto from, auto &opcode) {
        // Opcodes are case-insensitive per the SFZ spec — `Sample=` and
        // `sample=` should both parse. Normalize to lower-case at the source
        // so every downstream consumeOpcode("foo") match works.
        opcode.clear();
        while (from < s.size() && s[from] != ' ' && s[from] != '\t' && s[from] != '\n' &&
               s[from] != '\r')
        {
            if (s[from] == '=')
                return true;
            char c = s[from];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            opcode += c;
            from++;
        }
        return false;
    };

    // as sfizz: a word of name chars then '=' starts the next opcode
    auto opcodeStartsAt = [&](size_t from) {
        auto b = from;
        while (from < s.size() && (isDefineNameChar(s[from]) || s[from] == '$'))
            from++;
        return from > b && from < s.size() && s[from] == '=';
    };

    // spaces and single slashes stay in a value; comments, headers and opcodes end it
    auto readUntilEndOfKey = [&](size_t from) -> std::pair<std::string, int> {
        std::string res;
        auto atWordStart{false};
        while (from < s.size())
        {
            auto c = s[from];
            auto cn = from + 1 < s.size() ? s[from + 1] : '\0';
            if (c == '\n' || c == '\r' || c == '<' || (c == '/' && (cn == '/' || cn == '*')))
                return {res, (int)from};
            if (c == ' ' || c == '\t')
            {
                atWordStart = true;
            }
            else
            {
                if (atWordStart && opcodeStartsAt(from))
                    return {res, (int)from - 1};
                atWordStart = false;
            }
            res += c;
            from++;
        }
        return {res, (int)from};
    };

    auto stripTrailingAndQuotes = [](const auto &s) {
        auto ep = s.size(); // one past last kept char; size_t, so never go below 0
        while (ep > 0 &&
               (s[ep - 1] == ' ' || s[ep - 1] == '\t' || s[ep - 1] == '\n' || s[ep - 1] == '\r'))
        {
            ep--;
        }
        auto res = s.substr(0, ep);
        if (!res.empty())
        {
            if (res.size() > 1 && res[0] == '"' && res.back() == '"')
            {
                res = res.substr(1, res.size() - 2);
            }
        }
        return res;
    };

    auto e = s.size();
    std::string opcode;
    int line{1};
    for (auto cp = 0; cp < e; ++cp)
    {
        auto c = s[cp];
        auto cn = (cp < e - 1) ? s[cp + 1] : c;
        if (c == '\n')
            line++;

        switch (state)
        {
        case NOTHING:
        {
            if (c == '/' && cn == '*')
            {
                state = IN_MLCOM;
                cp++;
            }
            else if (c == '/')
            {
                // a lone '/' opening a token comments the line; in a value it is literal
                state = IN_SLCOM;
            }
            else if (c == '<')
            {
                state = IN_REGION;
                res.push_back({{}, {}});
            }
            else if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            {
            }
            else if (lookAheadForOpcode(cp, opcode))
            {
                cp += opcode.size() + 1;
                auto [key, pos] = readUntilEndOfKey(cp);
                cp = pos - 1;
                OpCode oc;
                oc.name = opcode;
                oc.value = stripTrailingAndQuotes(key);
                // After discussions on SFZ discord, SFZ with opcodes
                // before a header are invalid; and those opcodes can be
                // dropped
                if (!res.empty())
                    res.back().second.push_back(oc);
            }
            else
            {
                onError("Invalid syntax at " + std::to_string(line));
            }
        }
        break;
        case IN_REGION:
        {
            if (c == '>')
            {
                state = NOTHING;
#define HDR_HELPER(a)                                                                              \
    if (res.back().first.name == #a)                                                               \
        res.back().first.type = Header::a;
                HDR_HELPER(region);
                HDR_HELPER(group);
                HDR_HELPER(control);
                HDR_HELPER(global);
                HDR_HELPER(curve);
                HDR_HELPER(effect);
                HDR_HELPER(master);
                HDR_HELPER(midi);
                HDR_HELPER(sample);
                HDR_HELPER(unknown);
            }
            else if (c != ' ')
            {
                res.back().first.name += c;
            }
            else
            {
                onError("Invalid character '" + std::to_string(c) + "' in region at " +
                        std::to_string(line));
            }
        }
        break;
        case IN_SLCOM:
        {
            if (c == '\n' || c == '\r')
            {
                state = NOTHING;
            }
        }
        break;
        case IN_MLCOM:
        {
            if (c == '*' && cn == '/')
            {
                state = NOTHING;
                // onto the '/', which the loop steps past
                cp++;
            }
        }
        break;
        }
    }
    return res;
}

std::string SFZParser::expandIncludes(const std::string &contents, const fs::path &rootDir)
{
    IncludeExpander ex{rootDir, onError};
    std::string res;
    res.reserve(contents.size());
    ex.expand(contents, rootDir, res);
    return res;
}

std::string SFZParser::preprocessIncludes(const fs::path &f)
{
    std::string contents;
    if (!readWholeFile(f, contents))
    {
        onError("Unable to read SFZ file '" + f.u8string() + "'");
        return {};
    }

    IncludeExpander ex{f.parent_path(), onError};
    // Seed the stack so a file which includes itself is caught as a cycle
    ex.stack.push_back(canonicalOrNormal(f));
    std::string res;
    res.reserve(contents.size());
    ex.expand(contents, f.parent_path(), res);
    return res;
}

SFZParser::document_t SFZParser::parse(const fs::path &f) { return parse(preprocessIncludes(f)); }
} // namespace scxt::sfz_support
