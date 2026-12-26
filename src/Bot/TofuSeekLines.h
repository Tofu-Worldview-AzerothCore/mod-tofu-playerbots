/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// What bots say on their visits (TofuSeek), from a YAML file that can be edited while the server runs. Standard headers
// only, so it builds and tests without the core.
//
// A key is the path of its entry, such as "death_roller.greetings". Its value is a list of versions, one of which is
// picked each time; a version is a text, or a list of texts that are said one after the other.

#ifndef _PLAYERBOT_TOFUSEEKLINES_H
#define _PLAYERBOT_TOFUSEEKLINES_H

#include <cstddef>
#include <istream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace TofuSeek
{
class LineBook
{
public:
    using Texts = std::vector<std::string>;

    // False, with the mistake in `error`, when the file is not understood, a needed entry is missing or empty, or a text
    // is too long for the chat. `needed` are the keys the code asks for.
    bool Parse(std::istream& in, std::vector<std::string> const& needed, std::string& error);

    // Every version of a needed key.
    std::vector<Texts> const& Versions(std::string const& key) const { return _entries.at(key); }

    bool Empty() const { return _entries.empty(); }
    std::size_t Count() const;

private:
    std::map<std::string, std::vector<Texts>> _entries;
};

// Puts values in the place of {name}.
std::string FillIn(std::string text, std::vector<std::pair<std::string, std::string>> const& values);

// An amount as a player says it: "5g", "5 gold 50s", or "5" for gold. In copper; 0 when it is not clear.
unsigned int ReadMoney(std::string const& text);

// The words of a text, lower case, without anything else: "It's a MAP!" is "it s a map".
std::string Words(std::string const& text);

// The answers a riddle accepts are written "a map|map|chart". True when the text holds one of them as whole words.
bool IsAnswer(std::string const& text, std::string const& answers);
std::string FirstAnswer(std::string const& answers);
}  // namespace TofuSeek

#endif
