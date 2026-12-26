/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuSeekLines.h"

#include <algorithm>
#include <cctype>
#include <cstdint>

namespace TofuSeek
{
namespace
{
constexpr std::size_t SAY_LIMIT = 255;  // characters the chat takes
constexpr std::size_t LETTER_LIMIT = 2000;

// Reads "a text" at `at`. Nothing but a comment may follow it.
bool ReadQuoted(std::string const& line, std::size_t at, std::string& text, std::string& error)
{
    if (at >= line.size() || line[at] != '"')
    {
        error = "expected a text in \"quotes\"";
        return false;
    }
    for (++at; at < line.size() && line[at] != '"'; ++at)
    {
        if (line[at] != '\\')
        {
            text += line[at];
            continue;
        }
        char const next = ++at < line.size() ? line[at] : '\0';
        if (next == 'n')
            text += '\n';
        else if (next == '"' || next == '\\')
            text += next;
        else
        {
            error = "after a \\ only \", \\, or n may follow";
            return false;
        }
    }
    if (at >= line.size())
    {
        error = "the closing \" is missing; a text stays on one line";
        return false;
    }
    std::size_t const rest = line.find_first_not_of(' ', at + 1);
    if (rest != std::string::npos && line[rest] != '#')
    {
        error = "something follows the closing \"; a \" inside a text is written \\\"";
        return false;
    }
    if (text.empty())
        error = "the text is empty";
    return error.empty();
}
}  // namespace

// The file is valid YAML, but it is read line by line, so a mistake is named with its line number.
bool LineBook::Parse(std::istream& in, std::vector<std::string> const& needed, std::string& error)
{
    struct Key
    {
        std::size_t column;
        std::string path;
    };
    std::map<std::string, std::vector<Texts>> entries;
    std::vector<Key> keys;  // the open ones, outermost first
    std::size_t listColumn = std::string::npos;   // of the dashes of the open list
    std::size_t innerColumn = std::string::npos;  // of the dashes inside its last version, when that has several texts
    std::size_t number = 0;

    auto const fail = [&error, &number](std::string const& what)
    {
        error = "line " + std::to_string(number) + ": " + what;
        return false;
    };

    for (std::string line; std::getline(in, line);)
    {
        if (++number == 1 && line.starts_with("\xEF\xBB\xBF"))
            line.erase(0, 3);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        std::size_t const first = line.find_first_not_of(' ');
        if (first == std::string::npos || line[first] == '#')
            continue;
        if (line[first] == '\t')
            return fail("indent with spaces, not tabs");

        std::size_t at = first;
        std::vector<std::size_t> dashes;
        while (at < line.size() && line[at] == '-' && (at + 1 == line.size() || line[at + 1] == ' '))
        {
            dashes.push_back(at);
            at = std::min(line.find_first_not_of(' ', at + 1), line.size());
        }

        std::string text;
        std::string mistake;
        if (dashes.empty())
        {
            std::size_t const colon = line.find(':', at);
            if (line[at] == '"' || colon == std::string::npos)
                return fail("expected a dash before the text, or an entry such as \"goodbyes:\"");
            while (!keys.empty() && keys.back().column >= at)
                keys.pop_back();
            std::string const path = (keys.empty() ? "" : keys.back().path + ".") + line.substr(at, colon - at);
            if (entries.contains(path))
                return fail(path + " is there twice");
            if (!keys.empty() && !entries[keys.back().path].empty())
                return fail("the indentation does not fit: " + path + " stands inside a list");
            keys.push_back({at, path});
            entries[path];
            listColumn = innerColumn = std::string::npos;

            std::size_t const value = line.find_first_not_of(' ', colon + 1);
            if (value == std::string::npos || line[value] == '#')
                continue;
            if (!ReadQuoted(line, value, text, mistake))
                return fail(mistake);
            entries[path].push_back({text});
        }
        else
        {
            if (keys.empty() || dashes.front() < keys.back().column || dashes.size() > 2)
                return fail("the indentation does not fit");
            if (!ReadQuoted(line, at, text, mistake))
                return fail(mistake);
            std::vector<Texts>& versions = entries[keys.back().path];
            if (listColumn == std::string::npos)
            {
                if (!versions.empty())
                    return fail("a list after a text");
                listColumn = dashes.front();
            }
            if (dashes.front() == listColumn)
            {
                versions.push_back({text});
                innerColumn = dashes.size() == 2 ? dashes.back() : std::string::npos;
            }
            else if (dashes.size() == 1 && dashes.front() == innerColumn)
                versions.back().push_back(text);
            else
                return fail("the indentation does not fit the lines above");
        }
        if (text.size() > (keys.back().path.find(".letters.") != std::string::npos ? LETTER_LIMIT : SAY_LIMIT))
            return fail("the text has " + std::to_string(text.size()) + " characters, the chat takes " +
                        std::to_string(SAY_LIMIT));
    }

    for (std::string const& key : needed)
    {
        auto const it = entries.find(key);
        if (it == entries.end() || it->second.empty())
        {
            error = key + " is missing or empty";
            return false;
        }
    }
    _entries = std::move(entries);
    return true;
}

std::size_t LineBook::Count() const
{
    std::size_t count = 0;
    for (auto const& [key, versions] : _entries)
        for (Texts const& texts : versions)
            count += texts.size();
    return count;
}

std::string FillIn(std::string text, std::vector<std::pair<std::string, std::string>> const& values)
{
    for (auto const& [name, value] : values)
    {
        std::string const mark = "{" + name + "}";
        for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + value.size()))
            text.replace(at, mark.size(), value);
    }
    return text;
}

unsigned int ReadMoney(std::string const& text)
{
    constexpr std::size_t MAX_DIGITS = 6;
    uint64_t total = 0;
    bool withoutUnit = false;
    unsigned int amounts = 0;
    auto const is = [&text](std::size_t at, int (*test)(int))
    { return at < text.size() && test(static_cast<unsigned char>(text[at])); };

    for (std::size_t i = 0; i < text.size();)
    {
        if (!is(i, std::isdigit))
        {
            ++i;
            continue;
        }
        std::string digits;
        while (is(i, std::isdigit))
            digits += text[i++];
        // 1,000 and 1.5 are read differently around the world: better ask again than take the wrong stake.
        if (digits.size() > MAX_DIGITS || (i < text.size() && (text[i] == '.' || text[i] == ',') && is(i + 1, std::isdigit)))
            return 0;
        while (is(i, std::isspace))
            ++i;
        std::string unit;
        while (is(i, std::isalpha))
            unit += static_cast<char>(std::tolower(static_cast<unsigned char>(text[i++])));

        uint64_t worth = 0;
        if (unit.empty())
        {
            withoutUnit = true;
            worth = 10000;
        }
        else if (unit == "g" || unit == "gold")
            worth = 10000;
        else if (unit == "s" || unit == "silver")
            worth = 100;
        else if (unit == "c" || unit == "copper")
            worth = 1;
        else
            return 0;
        total += std::stoull(digits) * worth;
        ++amounts;
    }
    if ((withoutUnit && amounts > 1) || total > UINT32_MAX)
        return 0;
    return static_cast<unsigned int>(total);
}

std::string Words(std::string const& text)
{
    std::string words;
    for (char c : text)
    {
        if (std::isalnum(static_cast<unsigned char>(c)))
            words += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!words.empty() && words.back() != ' ')
            words += ' ';
    }
    if (!words.empty() && words.back() == ' ')
        words.pop_back();
    return words;
}

bool IsAnswer(std::string const& text, std::string const& answers)
{
    std::string const said = " " + Words(text) + " ";
    for (std::size_t start = 0; start <= answers.size();)
    {
        std::size_t const end = std::min(answers.find('|', start), answers.size());
        std::string const answer = Words(answers.substr(start, end - start));
        if (!answer.empty() && said.find(" " + answer + " ") != std::string::npos)
            return true;
        start = end + 1;
    }
    return false;
}

std::string FirstAnswer(std::string const& answers) { return answers.substr(0, answers.find('|')); }
}  // namespace TofuSeek
