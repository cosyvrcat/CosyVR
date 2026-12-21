/**
 * @file llvrkeyboard.cpp
 * @brief CosyVR: the on-screen keyboard shown in the headset, on a layer of its own.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * CosyVR Viewer, following the P373R VR Mod's approach. LGPL 2.1, see LICENSE.
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "llvrkeyboard.h"

#include "llagent.h"
#include "fsfloaterim.h"
#include "fsfloaternearbychat.h"
#include "fsnearbychatcontrol.h"
#include "llchatentry.h"
#include "llagentui.h"
#include "llavatarnamecache.h"
#include "lldir.h"
#include "llfile.h"
#include "llfocusmgr.h"
#include "llfontgl.h"
#include "llframetimer.h"
#include "llimview.h"
#include "llinstantmessage.h"
#include "llkeyboard.h"
#include "lllineeditor.h"
#include "llrender.h"
#include "lltexteditor.h"
#include "llviewercontrol.h"
#include "llviewerwindow.h"
#include "llvrlanguage.h"
#include "llwin32headers.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace
{
    enum EAction { TEXT, SPACE, BACKSPACE, ENTER, SHIFT, PAGE, HIDE, GEAR, LANGUAGE, GAP };
    struct KeyDef { std::string text; F32 width; EAction action; };
    typedef std::vector<std::vector<KeyDef>> rows_t;

    // Rows are 13 units wide, laid out like the headset's own keyboard. The letters come
    // from the layout (see letterRows()); the second page has the digits and symbols.
    const rows_t SYMBOL_ROWS = {
        { { "1", 1, TEXT }, { "2", 1, TEXT }, { "3", 1, TEXT }, { "4", 1, TEXT }, { "5", 1, TEXT }, { "6", 1, TEXT },
          { "7", 1, TEXT }, { "8", 1, TEXT }, { "9", 1, TEXT }, { "0", 1, TEXT }, { "-", 1, TEXT }, { "/", 1, TEXT },
          { "", 1, BACKSPACE } },
        { { "", 0.5f, GAP }, { "@", 1, TEXT }, { "#", 1, TEXT }, { "$", 1, TEXT }, { "&", 1, TEXT }, { "*", 1, TEXT },
          { "(", 1, TEXT }, { ")", 1, TEXT }, { "'", 1, TEXT }, { "\"", 1, TEXT }, { "_", 1, TEXT }, { "+", 1, TEXT },
          { "", 1.5f, ENTER } },
        { { ":(", 1, TEXT }, { ";)", 1, TEXT }, { "%", 1, TEXT }, { "~", 1, TEXT }, { ":", 1, TEXT }, { ";", 1, TEXT },
          { "<", 1, TEXT }, { ">", 1, TEXT }, { "[", 1, TEXT }, { "]", 1, TEXT }, { "=", 1, TEXT }, { "|", 1, TEXT },
          { "^", 1, TEXT } },
        { { "ABC", 2, PAGE }, { ":)", 1, TEXT }, { "", 6, SPACE }, { ",", 1, TEXT }, { ".", 1, TEXT }, { "", 2, HIDE } },
    };
    const std::vector<KeyDef> LETTERS_BOTTOM_ROW = { { "?123", 2, PAGE }, { "", 1, GEAR }, { "", 6, SPACE },
                                                     { "?", 1, TEXT }, { "!", 1, TEXT }, { "", 2, HIDE } };

    // A layout's three rows of letters with backspace, enter, shift, comma and full stop
    // around them. Letters are one unit wide, narrower when a row holds too many; what is
    // left of a row goes to its indent and its keys at the ends. `code`, if any, goes on the key
    // that changes the language, which takes its room from the space bar.
    rows_t letterRows(const std::vector<std::string>& layout, std::string code)
    {
        LLWString letters[3];
        for (size_t row = 0; row < 3 && row < layout.size(); ++row)
        {
            letters[row] = utf8str_to_wstring(layout[row]);
        }
        const F32 FIXED[3] = { 1.f, 1.5f, 3.5f }; // the narrowest the keys at the ends of each row get
        F32 unit = 1.f;
        for (S32 row = 0; row < 3; ++row)
        {
            if (!letters[row].empty())
            {
                unit = llmin(unit, (13.f - FIXED[row]) / letters[row].size());
            }
        }
        rows_t rows(4);
        for (S32 row = 0; row < 3; ++row)
        {
            const F32 extra = 13.f - FIXED[row] - letters[row].size() * unit;
            if (row == 2)
            {
                rows[row].push_back({ "", 1.5f + extra / 2.f, SHIFT });
            }
            else if (extra > 0.f)
            {
                rows[row].push_back({ "", extra / 2.f, GAP });
            }
            for (llwchar c : letters[row])
            {
                rows[row].push_back({ wstring_to_utf8str(LLWString(1, c)), unit, TEXT });
            }
            if (row == 0)
            {
                rows[row].push_back({ "", 1.f + extra / 2.f, BACKSPACE });
            }
            else if (row == 1)
            {
                rows[row].push_back({ "", 1.5f + extra / 2.f, ENTER });
            }
            else
            {
                rows[row].push_back({ ",", 1.f + extra / 4.f, TEXT });
                rows[row].push_back({ ".", 1.f + extra / 4.f, TEXT });
            }
        }
        rows[3] = LETTERS_BOTTOM_ROW;
        if (!code.empty())
        {
            LLStringUtil::toUpper(code);
            rows[3][2].width -= 1.f;
            rows[3].insert(rows[3].begin() + 2, { code, 1, LANGUAGE });
        }
        return rows;
    }

    F32 rowWidth(const std::vector<KeyDef>& row)
    {
        F32 width = 0.f;
        for (const KeyDef& key : row)
        {
            width += key.width;
        }
        return width;
    }

    // Image layout, pixels from the bottom left. Keys are UNIT square, rows hang down from
    // KEYS_TOP; the suggestion bar sits above them, the line of text being typed (when on) above
    // that, half as high so that the two take 1.5 times the bar alone (Sinan), the drag handle
    // below the body.
    const F32 MARGIN = 24.f;
    const F32 UNIT = (LLVRKeyboard::WIDTH - 2.f * MARGIN) / 13.f;
    const F32 KEYS_TOP = 440.f;
    const F32 SUGGEST_BOTTOM = 452.f, SUGGEST_TOP = 524.f;
    const F32 TEXT_BOTTOM = SUGGEST_TOP, TEXT_TOP = SUGGEST_TOP + LLVRKeyboard::TEXT_ROW;
    const F32 BODY_BOTTOM = 50.f, BODY_RADIUS = 28.f;
    const F32 HANDLE_HALF = 130.f, HANDLE_BOTTOM = LLVRKeyboard::HANDLE_Y - 11.f, HANDLE_TOP = LLVRKeyboard::HANDLE_Y + 11.f, HANDLE_REACH = 220.f;
    const F32 KEY_GAP = 5.f, KEY_RADIUS = 12.f;

    const size_t LOG_BUDGET = 8 << 20; // bytes of chat log read for suggestions, newest first; the nearby chat's as many again
    const U32 TYPED_WEIGHT = 5;        // a word typed here counts as much as this many in the logs
    const U32 PAIR_WEIGHT = 10;        // and a word seen after the previous one as this many seen anywhere
    // Only what the user wrote in private messages and nearby chat is learned, from the logs
    // and from typing (Sinan: what others say means nothing for what one will write; phone
    // keyboards learn only from what is typed). A word in one of those lines of the logs
    // counts this much.
    const U32 OWN_WEIGHT = 3;
    // Under that, the keyboard language's word list (app_settings/cosyvr_words, most frequent
    // first), as a phone keyboard's dictionary: words never written are suggested and swiped
    // too. Its first word counts DICTIONARY_WEIGHT, the DICTIONARY_HALF-th half that, the
    // 1000th a tenth: below one of the user's own words.
    const F32 DICTIONARY_WEIGHT = 2.f, DICTIONARY_HALF = 100.f;
    // What typing in private messages and nearby chat taught, kept from one login to the next
    // (words and which followed which, with their counts; never the messages), while word
    // suggestions are on. The settings' forget button deletes it.
    const char* const TYPED_FILE = "cosyvr_typed_words.txt";

    struct KeyBox { KeyDef def; LLRectf rect; };

    // The keys as laid out for the current layout; one keyboard is shown at a time.
    std::vector<KeyBox> sBoxes[2];
    std::string sLayout;              // the layout sBoxes[0] was built for
    bool sLanguageKey = false;        // and whether with the key that changes it
    std::string sChosen;              // the layout chosen where one writes now, empty: the usual, see followConversation()
    std::atomic<bool> sTurkic{ false }; // isTurkic(sLayout)

    bool isTurkic(const std::string& code) // Turkish and Azerbaijani case dotted and dotless i apart
    {
        return code == "tr" || code == "az";
    }

    void layOut(const rows_t& rows, std::vector<KeyBox>& boxes)
    {
        boxes.clear();
        for (size_t row = 0; row < rows.size(); ++row)
        {
            F32 left = MARGIN;
            const F32 top = KEYS_TOP - row * UNIT;
            for (const KeyDef& key : rows[row])
            {
                if (key.action != GAP)
                {
                    boxes.push_back({ key, LLRectf(left, top, left + key.width * UNIT, top - UNIT) });
                }
                left += key.width * UNIT;
            }
        }
    }

    // The layout shown: the one chosen where one writes now, while it is one of the user's.
    const LLVRLanguage::Language& currentLayout(const std::vector<const LLVRLanguage::Language*>& keyboards)
    {
        for (const LLVRLanguage::Language* keyboard : keyboards)
        {
            if (keyboard->code == sChosen)
            {
                return *keyboard;
            }
        }
        return LLVRLanguage::keyboard();
    }

    const std::vector<KeyBox>& keyBoxes(S32 page)
    {
        if (sBoxes[1].empty())
        {
            layOut(SYMBOL_ROWS, sBoxes[1]);
        }
        const std::vector<const LLVRLanguage::Language*> keyboards = LLVRLanguage::keyboards();
        const LLVRLanguage::Language& layout = currentLayout(keyboards);
        const bool several = keyboards.size() > 1;
        if (layout.code != sLayout || several != sLanguageKey || sBoxes[0].empty())
        {
            sLayout = layout.code;
            sLanguageKey = several;
            sTurkic = isTurkic(sLayout);
            layOut(letterRows(layout.keyboard, several ? sLayout : std::string()), sBoxes[0]);
        }
        return sBoxes[page];
    }

    LLRectf pasteRect()
    {
        return LLRectf(LLVRKeyboard::WIDTH - MARGIN - UNIT, TEXT_TOP, LLVRKeyboard::WIDTH - MARGIN, TEXT_BOTTOM);
    }

    // `paste`: with the paste key at its end.
    LLRectf lineRect(bool paste)
    {
        return LLRectf(MARGIN, TEXT_TOP, paste ? pasteRect().mLeft - KEY_GAP : LLVRKeyboard::WIDTH - MARGIN, TEXT_BOTTOM);
    }

    // The line of text's font, the largest that fits its row (the UI scale sizes them all), and
    // where the text goes in it. Fonts take UI units, which the UI scale turns into pixels.
    const LLFontGL* lineFont(bool paste, F32& left, F32& width)
    {
        const LLRectf row = lineRect(paste);
        left = (row.mLeft + KEY_RADIUS) / LLFontGL::sScaleX;
        width = (row.getWidth() - 2.f * KEY_RADIUS) / LLFontGL::sScaleX;
        const LLFontGL* font = nullptr;
        for (const LLFontGL* candidate : { LLFontGL::getFontSansSerifHuge(), LLFontGL::getFontSansSerifBig(), LLFontGL::getFontSansSerif() })
        {
            font = candidate ? candidate : font;
            if (font && font->getLineHeight() * LLFontGL::sScaleY <= LLVRKeyboard::TEXT_ROW)
            {
                break;
            }
        }
        return font;
    }

    LLRectf suggestionRect(S32 slot)
    {
        const F32 width = (LLVRKeyboard::WIDTH - 2.f * MARGIN) / 3.f;
        return LLRectf(MARGIN + slot * width, SUGGEST_TOP, MARGIN + (slot + 1) * width, SUGGEST_BOTTOM);
    }

    // Letters and case by Windows' own tables, so every layout's letters are known; only
    // Turkish and Azerbaijani i need their own rule.
    bool isLetter(llwchar c)
    {
        return c < 0x10000 && IsCharAlphaW((WCHAR)c);
    }

    llwchar lower(llwchar c, bool turkic = sTurkic)
    {
        if (c == 0x130) return 'i';
        if (c == 'I' && turkic) return 0x131;
        return c < 0x10000 ? (llwchar)(UINT_PTR)CharLowerW((LPWSTR)(UINT_PTR)c) : c;
    }

    llwchar upper(llwchar c)
    {
        if (c == 'i' && sTurkic) return 0x130;
        if (c == 0x131) return 'I';
        return c < 0x10000 ? (llwchar)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)c) : c;
    }

    std::string wordKey(const LLWString& word, bool turkic = sTurkic)
    {
        LLWString key = word;
        std::transform(key.begin(), key.end(), key.begin(), [turkic](llwchar c) { return lower(c, turkic); });
        return wstring_to_utf8str(key);
    }

    // Counts the words (2 to 24 letters) in a text, and which word followed which within a
    // sentence: across spaces and commas, not across other punctuation.
    void countText(const LLWString& text, LLVRKeyboard::Learned& learned, U32 weight, bool turkic = sTurkic)
    {
        std::string previous;
        size_t start = 0;
        for (size_t i = 0; i <= text.size(); ++i)
        {
            if (i < text.size() && isLetter(text[i]))
            {
                continue;
            }
            const size_t length = i - start;
            if (length > 24)
            {
                previous.clear();
            }
            else if (length > 0)
            {
                const std::string word = wordKey(text.substr(start, length), turkic);
                if (length >= 2)
                {
                    learned.words[word] += weight;
                }
                if (!previous.empty())
                {
                    learned.pairs[previous + ' ' + word] += weight;
                }
                previous = word;
            }
            if (i < text.size() && text[i] != ' ' && text[i] != ',')
            {
                previous.clear();
            }
            start = i + 1;
        }
    }

    // A chat log line's message: "[2026/11/20 21:03]  Name Resident: text" gives "text", and
    // `from` "Name Resident" (empty when the line names no one).
    LLWString logMessage(const LLWString& line, LLWString* from = nullptr)
    {
        size_t start = 0;
        if (!line.empty() && line[0] == '[')
        {
            const size_t close = line.find(']');
            start = close == LLWString::npos ? 0 : close + 1;
        }
        const size_t colon = line.find(':', start);
        if (from)
        {
            from->clear();
        }
        if (colon != LLWString::npos && colon - start < 64) // names are short; a later colon is the message's
        {
            if (from)
            {
                *from = line.substr(start, colon - start);
                LLWStringUtil::trim(*from);
            }
            start = colon + 1;
        }
        return line.substr(start);
    }

    F32 dictionaryWeight(U32 rank)
    {
        return DICTIONARY_WEIGHT * DICTIONARY_HALF / (DICTIONARY_HALF + (F32)rank);
    }

    // The names the user's own lines go by in the chat logs (LLIMModel::logToFile(): the
    // complete name when a display name is set, else the legacy name; "Resident" left off),
    // whichever of them the logs were written with.
    std::set<std::string> ownNames()
    {
        std::set<std::string> names;
        LLAvatarName av_name;
        if (LLAvatarNameCache::get(gAgentID, &av_name))
        {
            for (const std::string& name : { av_name.getCompleteName(), av_name.getCompleteName(false), av_name.getDisplayName(),
                                             av_name.getUserName(), av_name.getLegacyName() })
            {
                names.insert(name);
            }
        }
        std::string full;
        LLAgentUI::buildFullname(full);
        names.insert(full);
        const std::string RESIDENT = " Resident";
        for (std::string name : std::set<std::string>(names))
        {
            if (name.size() > RESIDENT.size() && name.compare(name.size() - RESIDENT.size(), RESIDENT.size(), RESIDENT) == 0)
            {
                names.insert(name.substr(0, name.size() - RESIDENT.size()));
            }
        }
        names.erase(std::string());
        return names;
    }

    std::string wordList(const std::string& code)
    {
        return gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "cosyvr_words", code + ".txt");
    }

    // The word lists' paths for LanguageGuess, by language; Azerbaijani has Turkish's, see there.
    std::map<std::string, std::string> wordLists(const std::vector<const LLVRLanguage::Language*>& languages)
    {
        std::map<std::string, std::string> lists;
        for (const LLVRLanguage::Language* language : languages)
        {
            lists[language->code] = wordList(language->code == "az" ? "tr" : language->code);
        }
        return lists;
    }

    // Worker thread: a language's word list, one word a line, most frequent first: each
    // word's rank.
    LLVRKeyboard::word_map_t loadDictionary(std::string path)
    {
        LLVRKeyboard::word_map_t words;
        std::ifstream file(std::filesystem::path(ll_convert_string_to_wide(path)), std::ios::binary);
        std::string line;
        U32 rank = 0;
        while (std::getline(file, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            if (!line.empty())
            {
                words.emplace(line, rank++);
            }
        }
        LL_INFOS("VR") << "Word list " << path << ": " << words.size() << " words" << LL_ENDL;
        return words;
    }

    // What a chat log is of, by its name without ".txt": the nearby chat ("chat", or
    // "chat-2026-11-28" with LogFileNamewithDate), a conversation with one other avatar
    // (LLIMModel::getHistoryFileName()), or a group's (" (group)") or a conference
    // (" Conference "), which are not read.
    enum ELog { NEARBY_LOG, PRIVATE_LOG, OTHER_LOG };
    ELog logKind(const std::string& stem)
    {
        if (stem == "chat" || (stem.size() == 15 && stem.compare(0, 5, "chat-") == 0 && isdigit((unsigned char)stem[5])))
        {
            return NEARBY_LOG;
        }
        return stem.find(" (group)") == std::string::npos && stem.find(" Conference") == std::string::npos ? PRIVATE_LOG : OTHER_LOG;
    }

    // The typed file's text: under each language's "[code]" line "count word" or "count word
    // next" a line; and back. Files from before 0.6.22 have no "[code]": theirs comes under "".
    std::string typedText(const LLVRKeyboard::by_language_t& typed)
    {
        std::ostringstream out;
        for (const auto& language : typed)
        {
            out << '[' << language.first << "]\n";
            for (const auto& word : language.second.words)
            {
                out << word.second << ' ' << word.first << '\n';
            }
            for (const auto& pair : language.second.pairs)
            {
                out << pair.second << ' ' << pair.first << '\n';
            }
        }
        return out.str();
    }

    LLVRKeyboard::by_language_t parseTyped(const std::string& text)
    {
        LLVRKeyboard::by_language_t typed;
        std::istringstream in(text);
        std::string line, code;
        while (std::getline(in, line))
        {
            if (line.size() > 2 && line.front() == '[' && line.back() == ']')
            {
                code = line.substr(1, line.size() - 2);
                continue;
            }
            std::istringstream fields(line);
            U32 count = 0;
            std::string word, next;
            if (!(fields >> count >> word) || count == 0)
            {
                continue;
            }
            if (fields >> next)
            {
                typed[code].pairs[word + ' ' + next] += count;
            }
            else
            {
                typed[code].words[word] += count;
            }
        }
        return typed;
    }

    // Tells which keyboard language a text is in, for what says nothing of the keyboard it was
    // typed on (the chat logs, typed files from before 0.6.22): the one whose word list makes
    // its words likeliest.
    class LanguageGuess
    {
    public:
        typedef std::map<std::string, F32> scores_t; // by language code, the log of the text's likelihood

        void add(const std::string& code, const LLVRKeyboard::word_map_t& ranks)
        {
            mLists[code] = std::unordered_map<std::string, U32>(ranks.begin(), ranks.end());
        }

        scores_t score(const LLWString& text) const
        {
            scores_t scores;
            LLWString word;
            for (size_t i = 0; i <= text.size(); ++i)
            {
                if (i < text.size() && isLetter(text[i]))
                {
                    word += text[i];
                    continue;
                }
                if (!word.empty())
                {
                    const std::string key = wordKey(word, false), turkic_key = wordKey(word, true);
                    for (const auto& list : mLists)
                    {
                        const auto found = list.second.find(isTurkic(list.first) ? turkic_key : key);
                        // shortcut: Azerbaijani has no word list, it is Turkish (its list) with a schwa;
                        // written without one it passes for Turkish (a hair likelier, so no tie), until
                        // there is a list.
                        const bool azerbaijani = list.first == "az";
                        F32 rank = found == list.second.end() ? UNKNOWN : (F32)found->second + (azerbaijani ? 11.f : 10.f);
                        if (azerbaijani && turkic_key.find("\xC9\x99") != std::string::npos)
                        {
                            rank = 1000.f;
                        }
                        scores[list.first] -= logf(rank);
                    }
                    word.clear();
                }
            }
            return scores;
        }

        // The likeliest, but `usual` unless another is clearly likelier: many short words
        // ("ok", "no") are in several lists.
        static std::string best(const scores_t& scores, const std::string& usual)
        {
            const auto likeliest = std::max_element(scores.begin(), scores.end(),
                                                    [](const auto& a, const auto& b) { return a.second < b.second; });
            const auto as_usual = scores.find(usual);
            return likeliest == scores.end() || (as_usual != scores.end() && likeliest->second - as_usual->second <= SURE) ? usual
                                                                                                                         : likeliest->first;
        }

        static void addTo(scores_t& total, const scores_t& scores)
        {
            for (const auto& score : scores)
            {
                total[score.first] += score.second;
            }
        }

    private:
        static constexpr F32 UNKNOWN = 100000.f, SURE = 3.f; // a word in no list ranks this; ln(20)
        std::map<std::string, std::unordered_map<std::string, U32>> mLists;
    };

    // Worker thread.
    LanguageGuess loadGuess(std::map<std::string, std::string> lists)
    {
        LanguageGuess guess;
        for (const auto& list : lists)
        {
            guess.add(list.first, loadDictionary(list.second));
        }
        return guess;
    }

    // For the languages of LLVRLanguage::keyboards(), which it was loaded for: what language a
    // conversation is in, see followConversation().
    LanguageGuess sGuess;
    std::future<LanguageGuess> sGuessLoading;
    std::string sGuessFor;

    // The texts of one conversation, each into the language it is in: the conversation's own
    // unless it clearly is another. `usual` is for a conversation that does not tell either.
    void countByLanguage(const std::vector<LLWString>& texts, const LanguageGuess& guess, const std::string& usual,
                         LLVRKeyboard::by_language_t& learned)
    {
        std::vector<LanguageGuess::scores_t> scores;
        LanguageGuess::scores_t total;
        for (const LLWString& text : texts)
        {
            scores.push_back(guess.score(text));
            LanguageGuess::addTo(total, scores.back());
        }
        const std::string own = LanguageGuess::best(total, usual);
        for (size_t i = 0; i < texts.size(); ++i)
        {
            const std::string language = LanguageGuess::best(scores[i], own);
            countText(texts[i], learned[language], OWN_WEIGHT, isTurkic(language));
        }
    }

    // What a typed file from before 0.6.22 holds under no language, likewise.
    void sortTyped(LLVRKeyboard::by_language_t& typed, const LanguageGuess& guess, const std::string& usual)
    {
        const auto unsorted = typed.find(std::string());
        if (unsorted == typed.end())
        {
            return;
        }
        const LLVRKeyboard::Learned old = unsorted->second;
        typed.erase(unsorted);
        LanguageGuess::scores_t total;
        for (const auto& word : old.words)
        {
            LanguageGuess::addTo(total, guess.score(utf8str_to_wstring(word.first)));
        }
        const std::string own = LanguageGuess::best(total, usual);
        for (const auto& word : old.words)
        {
            typed[LanguageGuess::best(guess.score(utf8str_to_wstring(word.first)), own)].words[word.first] += word.second;
        }
        for (const auto& pair : old.pairs)
        {
            typed[LanguageGuess::best(guess.score(utf8str_to_wstring(pair.first)), own)].pairs[pair.first] += pair.second;
        }
    }

    // Worker thread: what the user wrote in the newest private chat logs and the nearby chat's
    // (logKind(), lines from one of `own`), up to LOG_BUDGET bytes of each; and the typed file
    // at `typed_path`. Both by language: `lists` are the languages with a keyboard and their
    // word lists' paths, `usual` the keyboard's now.
    std::pair<LLVRKeyboard::by_language_t, LLVRKeyboard::by_language_t> loadLog(std::string dir, std::set<std::string> own, std::string typed_path,
                                                                                std::map<std::string, std::string> lists, std::string usual)
    {
        namespace fs = std::filesystem;
        const LanguageGuess guess = loadGuess(lists);
        LLVRKeyboard::by_language_t learned;
        std::error_code error;
        std::vector<fs::directory_entry> logs;
        for (const fs::directory_entry& entry : fs::directory_iterator(fs::path(ll_convert_string_to_wide(dir)), error))
        {
            if (entry.is_regular_file(error) && entry.path().extension() == L".txt"
                && logKind(ll_convert_wide_to_string(entry.path().stem().wstring())) != OTHER_LOG)
            {
                logs.push_back(entry);
            }
        }
        std::sort(logs.begin(), logs.end(), [&](const fs::directory_entry& a, const fs::directory_entry& b)
                  { return a.last_write_time(error) > b.last_write_time(error); });
        // The nearby chat's, mostly others' lines, has a budget of its own: it would use up the
        // private messages'.
        size_t budgets[2] = { LOG_BUDGET, LOG_BUDGET };
        for (const fs::directory_entry& log : logs)
        {
            size_t& budget = budgets[logKind(ll_convert_wide_to_string(log.path().stem().wstring())) == NEARBY_LOG ? 0 : 1];
            const size_t size = (size_t)log.file_size(error);
            std::string text(std::min(budget, size), '\0');
            if (error || text.empty())
            {
                continue;
            }
            // Of a log longer than what is left of the budget, its end: the newest lines.
            std::ifstream file(log.path(), std::ios::binary);
            file.seekg(size - text.size());
            file.read(text.data(), text.size());
            text.resize((size_t)file.gcount());
            budget -= text.size();
            size_t line_start = text.size() < size ? std::min(text.find('\n'), text.size()) : 0;
            std::vector<LLWString> messages;
            while (line_start < text.size())
            {
                size_t line_end = text.find('\n', line_start);
                line_end = line_end == std::string::npos ? text.size() : line_end;
                LLWString from;
                const LLWString message = logMessage(utf8str_to_wstring(text.substr(line_start, line_end - line_start)), &from);
                if (own.count(wstring_to_utf8str(from)))
                {
                    messages.push_back(message);
                }
                line_start = line_end + 1;
            }
            countByLanguage(messages, guess, usual, learned);
        }
        std::ifstream file(fs::path(ll_convert_string_to_wide(typed_path)), std::ios::binary);
        LLVRKeyboard::by_language_t typed = parseTyped(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
        sortTyped(typed, guess, usual);
        LL_INFOS("VR") << "Word suggestions: read " << logs.size() << " private and nearby chat logs" << LL_ENDL;
        for (const auto& list : lists)
        {
            LL_INFOS("VR") << "Word suggestions, " << list.first << ": " << learned[list.first].words.size() << " words and "
                           << learned[list.first].pairs.size() << " word pairs from the logs, " << typed[list.first].words.size()
                           << " words typed before" << LL_ENDL;
        }
        return { learned, typed };
    }

    // The conversation the focused field writes into. `key`: what its language is kept under,
    // "nearby" or the IM session's id, which with one other avatar or a group is the same each
    // time; empty for a field of no conversation. `learns`: what is typed there is learned from: a
    // private message, that is a conversation with one other avatar, or nearby chat (its
    // window's text field, or the chat bar).
    struct Conversation { std::string key; LLUUID session; bool learns = false; };
    Conversation conversation()
    {
        Conversation here;
        LLView* focus = dynamic_cast<LLView*>(gFocusMgr.getKeyboardFocus());
        here.learns = dynamic_cast<FSNearbyChatControl*>(focus) != nullptr;
        for (LLView* view = focus; view && !here.learns; view = view->getParent())
        {
            if (const FSFloaterIM* im = dynamic_cast<const FSFloaterIM*>(view))
            {
                here.session = im->getSessionID();
                here.key = here.session.asString();
                here.learns = im->isP2PSessionType();
                return here;
            }
            if (FSFloaterNearbyChat* nearby = dynamic_cast<FSFloaterNearbyChat*>(view))
            {
                here.learns = nearby->getChatBox() == focus;
                break;
            }
        }
        here.key = here.learns ? "nearby" : "";
        return here;
    }

    bool learnsHere()
    {
        return conversation().learns;
    }

    // gSavedPerAccountSettings: the layout chosen in each conversation, by Conversation::key.
    const char* const CONVERSATION_KEYBOARDS = "CosyVRConversationKeyboards";

    // The language of an IM session's newest messages, the ones read from its log too, whoever
    // wrote them; `usual` when they do not tell. Nothing is learned from them.
    std::string sessionLanguage(const LLUUID& session_id, const std::string& usual)
    {
        LanguageGuess::scores_t total;
        S32 left = 50;
        if (const LLIMModel::LLIMSession* session = LLIMModel::getInstance()->findIMSession(session_id))
        {
            for (const LLSD& message : session->mMsgs) // the newest first
            {
                const std::string text = message["message"].asString();
                if (message["from"].asString() != SYSTEM_FROM && text.find("://") == std::string::npos) // a link's words are English
                {
                    LanguageGuess::addTo(total, sGuess.score(utf8str_to_wstring(text)));
                }
                if (--left <= 0)
                {
                    break;
                }
            }
        }
        return LanguageGuess::best(total, usual);
    }

    // A message to a script's channel ("/1 menu"): not something said.
    bool channelCommand(const LLWString& text)
    {
        const size_t digit = text.size() > 1 && text[1] == '-' ? 2 : 1;
        return text.size() > digit && text[0] == '/' && text[digit] >= '0' && text[digit] <= '9';
    }

    // What was learned in the language of the keyboard's layout.
    const LLVRKeyboard::Learned& inLayout(const LLVRKeyboard::by_language_t& learned)
    {
        static const LLVRKeyboard::Learned NOTHING;
        const auto it = learned.find(sLayout);
        return it == learned.end() ? NOTHING : it->second;
    }

    // Calls f(key, count) for the entries of a word map that begin with prefix.
    template <typename F>
    void withPrefix(const LLVRKeyboard::word_map_t& words, const std::string& prefix, F f)
    {
        for (auto it = words.lower_bound(prefix); it != words.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
        {
            f(it->first, it->second);
        }
    }

    // The focused text field's text and cursor; false when the focus is not a text field. A
    // password's letters come as asterisks: what is shown or suggested must not give it away.
    bool focusedText(LLWString& text, S32& cursor)
    {
        LLFocusableElement* focus = gFocusMgr.getKeyboardFocus();
        if (LLLineEditor* line = dynamic_cast<LLLineEditor*>(focus))
        {
            text = line->getDrawAsterixes() ? LLWString(line->getWText().size(), '*') : line->getWText();
            cursor = line->getCursor();
            return true;
        }
        if (LLTextEditor* editor = dynamic_cast<LLTextEditor*>(focus))
        {
            text = editor->getWText();
            cursor = editor->getCursorPos();
            return true;
        }
        return false;
    }

    // The focused text field's paste and selection. A dynamic_cast to LLEditMenuHandler finds none
    // in a conversation's field: LLTextBase inherits it protected, which only this cast gets past.
    LLEditMenuHandler* focusedField()
    {
        LLFocusableElement* focus = gFocusMgr.getKeyboardFocus();
        if (LLLineEditor* line = dynamic_cast<LLLineEditor*>(focus))
        {
            return line;
        }
        return (LLEditMenuHandler*)dynamic_cast<LLTextEditor*>(focus);
    }

    // Puts the focused text field's cursor at `pos` of its text, with nothing selected.
    void setFocusedCursor(S32 pos)
    {
        LLFocusableElement* focus = gFocusMgr.getKeyboardFocus();
        if (LLLineEditor* line = dynamic_cast<LLLineEditor*>(focus))
        {
            line->deselect();
            line->setCursor(pos);
        }
        else if (LLTextEditor* editor = dynamic_cast<LLTextEditor*>(focus))
        {
            editor->deselect();
            editor->setCursorPos(pos);
        }
    }

    // The word before `cursor`, as typed.
    LLWString wordBefore(const LLWString& text, S32 cursor)
    {
        const S32 end = llclamp(cursor, 0, (S32)text.size());
        S32 start = end;
        while (start > 0 && isLetter(text[start - 1]))
        {
            --start;
        }
        return text.substr(start, end - start);
    }

    // How many letters of a word follow `cursor` at once.
    S32 lettersAfter(const LLWString& text, S32 cursor)
    {
        const S32 start = llclamp(cursor, 0, (S32)text.size());
        S32 end = start;
        while (end < (S32)text.size() && isLetter(text[end]))
        {
            ++end;
        }
        return end - start;
    }

    // As from the real keyboard, whose last key the fields look at: a combo box took a deleted
    // letter for a typed one and put its suggestion back (Sinan: the search would not delete).
    void sendKey(KEY key)
    {
        gKeyboard->setCurrentKey(key);
        gViewerWindow->handleKey(key, MASK_NONE);
    }

    // Drawing in image pixels. Untextured, in the current 2D projection.
    void triangle(F32 x0, F32 y0, F32 x1, F32 y1, F32 x2, F32 y2)
    {
        gGL.vertex2f(x0, y0);
        gGL.vertex2f(x1, y1);
        gGL.vertex2f(x2, y2);
    }

    void quad(F32 x0, F32 y0, F32 x1, F32 y1, F32 x2, F32 y2, F32 x3, F32 y3)
    {
        triangle(x0, y0, x1, y1, x2, y2);
        triangle(x0, y0, x2, y2, x3, y3);
    }

    void roundedRect(const LLRectf& r, F32 radius, const LLColor4& color)
    {
        radius = llmin(radius, r.getWidth() / 2.f, r.getHeight() / 2.f);
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.color4fv(color.mV);
        gGL.begin(LLRender::TRIANGLES);
        quad(r.mLeft + radius, r.mBottom, r.mRight - radius, r.mBottom, r.mRight - radius, r.mTop, r.mLeft + radius, r.mTop);
        quad(r.mLeft, r.mBottom + radius, r.mLeft + radius, r.mBottom + radius, r.mLeft + radius, r.mTop - radius, r.mLeft, r.mTop - radius);
        quad(r.mRight - radius, r.mBottom + radius, r.mRight, r.mBottom + radius, r.mRight, r.mTop - radius, r.mRight - radius, r.mTop - radius);
        const F32 cx[4] = { r.mRight - radius, r.mLeft + radius, r.mLeft + radius, r.mRight - radius };
        const F32 cy[4] = { r.mTop - radius, r.mTop - radius, r.mBottom + radius, r.mBottom + radius };
        const S32 STEPS = 6;
        for (S32 corner = 0; corner < 4; ++corner)
        {
            for (S32 i = 0; i < STEPS; ++i)
            {
                const F32 a0 = (corner + (F32)i / STEPS) * F_PI_BY_TWO, a1 = (corner + (F32)(i + 1) / STEPS) * F_PI_BY_TWO;
                triangle(cx[corner], cy[corner], cx[corner] + radius * cosf(a0), cy[corner] + radius * sinf(a0),
                         cx[corner] + radius * cosf(a1), cy[corner] + radius * sinf(a1));
            }
        }
        gGL.end();
    }

    // A stroke of the given width along a polyline.
    void stroke(const std::vector<LLVector2>& points, F32 width, const LLColor4& color, bool closed = false)
    {
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.color4fv(color.mV);
        gGL.begin(LLRender::TRIANGLES);
        const size_t count = points.size();
        for (size_t i = 0; i + (closed ? 0 : 1) < count; ++i)
        {
            const LLVector2& a = points[i];
            const LLVector2& b = points[(i + 1) % count];
            LLVector2 normal(a.mV[VY] - b.mV[VY], b.mV[VX] - a.mV[VX]);
            normal.normVec();
            normal *= width / 2.f;
            quad(a.mV[VX] - normal.mV[VX], a.mV[VY] - normal.mV[VY], b.mV[VX] - normal.mV[VX], b.mV[VY] - normal.mV[VY],
                 b.mV[VX] + normal.mV[VX], b.mV[VY] + normal.mV[VY], a.mV[VX] + normal.mV[VX], a.mV[VY] + normal.mV[VY]);
            // Square caps hide the notches where segments meet.
            const F32 h = width / 2.f;
            quad(b.mV[VX] - h, b.mV[VY] - h, b.mV[VX] + h, b.mV[VY] - h, b.mV[VX] + h, b.mV[VY] + h, b.mV[VX] - h, b.mV[VY] + h);
        }
        gGL.end();
    }

    // Icons for the keys that have no letter, s = half their size.
    void drawIcon(EAction action, F32 cx, F32 cy, F32 s, bool lit, bool locked, const LLColor4& color)
    {
        const F32 w = s * 0.16f;
        switch (action)
        {
        case BACKSPACE:
            stroke({ { cx - s, cy }, { cx - s * 0.45f, cy + s * 0.55f }, { cx + s, cy + s * 0.55f },
                     { cx + s, cy - s * 0.55f }, { cx - s * 0.45f, cy - s * 0.55f } }, w, color, true);
            stroke({ { cx - s * 0.05f, cy + s * 0.25f }, { cx + s * 0.5f, cy - s * 0.25f } }, w, color);
            stroke({ { cx - s * 0.05f, cy - s * 0.25f }, { cx + s * 0.5f, cy + s * 0.25f } }, w, color);
            break;
        case ENTER:
            stroke({ { cx + s * 0.7f, cy + s * 0.6f }, { cx + s * 0.7f, cy - s * 0.2f }, { cx - s * 0.8f, cy - s * 0.2f } }, w, color);
            stroke({ { cx - s * 0.35f, cy + s * 0.25f }, { cx - s * 0.8f, cy - s * 0.2f }, { cx - s * 0.35f, cy - s * 0.65f } }, w, color);
            break;
        case SHIFT:
        {
            const std::vector<LLVector2> arrow = { { cx, cy + s * 0.85f }, { cx + s * 0.8f, cy + s * 0.05f }, { cx + s * 0.38f, cy + s * 0.05f },
                                                   { cx + s * 0.38f, cy - s * 0.55f }, { cx - s * 0.38f, cy - s * 0.55f },
                                                   { cx - s * 0.38f, cy + s * 0.05f }, { cx - s * 0.8f, cy + s * 0.05f } };
            if (lit)
            {
                gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
                gGL.color4fv(color.mV);
                gGL.begin(LLRender::TRIANGLES);
                triangle(cx, cy + s * 0.85f, cx + s * 0.8f, cy + s * 0.05f, cx - s * 0.8f, cy + s * 0.05f);
                quad(cx - s * 0.38f, cy - s * 0.55f, cx + s * 0.38f, cy - s * 0.55f, cx + s * 0.38f, cy + s * 0.05f, cx - s * 0.38f, cy + s * 0.05f);
                gGL.end();
            }
            stroke(arrow, w, color, true);
            if (locked)
            {
                stroke({ { cx - s * 0.5f, cy - s * 0.85f }, { cx + s * 0.5f, cy - s * 0.85f } }, w, color);
            }
            break;
        }
        case HIDE:
            stroke({ { cx - s * 0.6f, cy + s * 0.25f }, { cx, cy - s * 0.3f }, { cx + s * 0.6f, cy + s * 0.25f } }, w, color);
            break;
        case GEAR:
        {
            // A gear: eight teeth round a ring.
            std::vector<LLVector2> outline, hole;
            const S32 TEETH = 8;
            for (S32 tooth = 0; tooth < TEETH; ++tooth)
            {
                const F32 a = F_TWO_PI * tooth / TEETH;
                const F32 offsets[4] = { -0.3f, -0.17f, 0.17f, 0.3f }, radii[4] = { 0.62f, 0.9f, 0.9f, 0.62f };
                for (S32 i = 0; i < 4; ++i)
                {
                    outline.emplace_back(cx + s * radii[i] * cosf(a + offsets[i]), cy + s * radii[i] * sinf(a + offsets[i]));
                }
            }
            for (S32 i = 0; i < 16; ++i)
            {
                hole.emplace_back(cx + s * 0.28f * cosf(F_TWO_PI * i / 16), cy + s * 0.28f * sinf(F_TWO_PI * i / 16));
            }
            stroke(outline, w, color, true);
            stroke(hole, w, color, true);
            break;
        }
        default:
            break;
        }
    }

    // Swipe typing: a word's path is the line through its letters' keys; the one the laser
    // drew is compared with each word's at SWIPE_SAMPLES points spread evenly along both.
    // A word is kept when they lie within SWIPE_MOST_APART keys of each other on average.
    const S32 SWIPE_SAMPLES = 32;
    const F32 SWIPE_MOST_APART = 1.2f;  // keys
    const F32 SWIPE_SHAPE_WEIGHT = 12.f; // against the log of how often a word was seen
    const F32 SWIPE_POINT_STEP = 4.f;   // pixels the laser moves before a new point is kept
    const F32 TRAIL_LIFE = 0.45f;       // seconds a point of the trail takes to fade
    const F32 TRAIL_STEP = 3.f;         // pixels between the points of its smooth curve, at most
    const F32 TRAIL_TURN = 8.f * DEG_TO_RAD; // and the most it turns from one to the next
    // A press only becomes a swipe once the laser has gone this far (keys) over this long
    // (seconds) after leaving its key; quicker or shorter, it is a tap that typed its letter.
    // Fast typing with both hands moved the laser off the key before the release and swiped.
    const F32 SWIPE_MIN_PATH = 1.5f;
    const F32 SWIPE_MIN_TIME = 0.25f;

    // Spreads a path's length evenly over n points.
    std::vector<LLVector2> resample(const std::vector<LLVector2>& path, S32 n)
    {
        std::vector<LLVector2> out;
        if (path.empty())
        {
            return out;
        }
        F32 total = 0.f;
        for (size_t i = 1; i < path.size(); ++i)
        {
            total += dist_vec(path[i - 1], path[i]);
        }
        if (total <= 0.f)
        {
            return std::vector<LLVector2>(n, path[0]);
        }
        const F32 step = total / (n - 1);
        out.push_back(path[0]);
        F32 along = 0.f; // length of the path before point i - 1
        size_t i = 1;
        for (S32 k = 1; k < n - 1; ++k)
        {
            const F32 target = step * k;
            while (i < path.size() - 1 && along + dist_vec(path[i - 1], path[i]) < target)
            {
                along += dist_vec(path[i - 1], path[i]);
                ++i;
            }
            const F32 segment = dist_vec(path[i - 1], path[i]);
            out.push_back(lerp(path[i - 1], path[i], segment > 0.f ? llclamp((target - along) / segment, 0.f, 1.f) : 0.f));
        }
        out.push_back(path.back());
        return out;
    }

    // The swipe trail as a smooth curve, see TRAIL_STEP and TRAIL_TURN: pieces of
    // parabola that join at the middles of the stretches between its points, from the first
    // point to the last. Each bends towards its point and stays inside the corner the laser
    // turned there. Straight stretches from point to point looked angular (Sinan). A point of
    // the curve has a place and a time, as the trail's do.
    template <class Point>
    std::vector<Point> smoothTrail(const std::vector<Point>& trail)
    {
        if (trail.size() < 3)
        {
            return trail;
        }
        auto middle = [](const Point& a, const Point& b) { return Point{ (a.pos + b.pos) * 0.5f, (a.time + b.time) / 2.0 }; };
        std::vector<Point> out(1, trail.front());
        auto piece = [&](const Point& from, const Point& bend, const Point& to)
        {
            // A turn back within a few pixels, in as few steps, showed its corners.
            LLVector2 in = bend.pos - from.pos, on = to.pos - bend.pos;
            const F32 length = in.normalize() + on.normalize(), turn = acosf(llclamp(in * on, -1.f, 1.f));
            const S32 steps = llclamp((S32)ceilf(llmax(length / TRAIL_STEP, turn / TRAIL_TURN)), 1, 32);
            for (S32 k = 1; k <= steps; ++k)
            {
                const F32 t = (F32)k / steps, a = (1.f - t) * (1.f - t), b = 2.f * t * (1.f - t), c = t * t;
                out.push_back({ from.pos * a + bend.pos * b + to.pos * c, from.time * a + bend.time * b + to.time * c });
            }
        };
        const size_t last = trail.size() - 1;
        out.push_back(middle(trail[0], trail[1]));
        for (size_t i = 1; i < last; ++i)
        {
            piece(middle(trail[i - 1], trail[i]), trail[i], middle(trail[i], trail[i + 1]));
        }
        out.push_back(trail[last]);
        return out;
    }

    void label(const LLWString& text, F32 cx, F32 cy, const LLColor4& color)
    {
        if (const LLFontGL* font = LLFontGL::getFontSansSerifHuge())
        {
            // Fonts take UI units, which the UI scale turns into pixels.
            font->render(text, 0, cx / LLFontGL::sScaleX, cy / LLFontGL::sScaleY, color, LLFontGL::HCENTER, LLFontGL::VCENTER);
        }
    }
}

S32 LLVRKeyboard::height()
{
    static LLCachedControl<bool> text(gSavedSettings, "CosyVRKeyboardText", true);
    return text ? HEIGHT + TEXT_ROW : HEIGHT;
}

LLVRKeyboard::Hit LLVRKeyboard::hitAt(S32 px, S32 py) const
{
    const F32 x = (F32)px + 0.5f, y = (F32)py + 0.5f;
    Hit hit;
    if (x < 0.f || x >= WIDTH || y < 0.f || y >= height())
    {
        return hit;
    }
    if (height() > HEIGHT && mCanPaste && pasteRect().pointInRect(x, y))
    {
        hit.part = PASTE;
        return hit;
    }
    if (height() > HEIGHT && lineRect(mCanPaste).pointInRect(x, y))
    {
        hit.part = LINE;
        return hit;
    }
    for (S32 slot = 0; slot < 3; ++slot)
    {
        if (suggestionRect(slot).pointInRect(x, y))
        {
            hit.part = SUGGESTION;
            hit.index = slot;
            return hit;
        }
    }
    const std::vector<KeyBox>& boxes = keyBoxes(mPage);
    for (size_t i = 0; i < boxes.size(); ++i)
    {
        if (boxes[i].rect.pointInRect(x, y))
        {
            hit.part = KEY;
            hit.index = (S32)i;
            return hit;
        }
    }
    if (fabsf(x - WIDTH / 2.f) < HANDLE_REACH && y < BODY_BOTTOM)
    {
        hit.part = HANDLE;
        return hit;
    }
    hit.part = y >= BODY_BOTTOM ? BODY : NONE;
    return hit;
}

// Which part of a line of text too long for its row shows: it stays put while the cursor moves
// about in it, and goes along when the cursor comes near an end past which there is more. So
// one can press on any letter, and reach the rest by pressing near the end.
void LLVRKeyboard::scrollLine()
{
    F32 left = 0.f, width = 0.f;
    const LLFontGL* font = lineFont(mCanPaste, left, width);
    const S32 size = (S32)mLine.size();
    if (!font || size == 0 || mLineCursor == 0)
    {
        mLineFirst = 0;
        return;
    }
    const F32 beside = width / 4.f; // kept in view on that side of the cursor
    const llwchar* text = mLine.c_str();
    auto ending = [&](F32 room, S32 end) { return font->firstDrawableChar(text, room, size, end - 1); };
    mLineFirst = llclamp(mLineFirst, 0, ending(width, size)); // no empty room after the text's end
    const F32 before = mLineCursor > mLineFirst ? font->getWidthF32(text, mLineFirst, mLineCursor - mLineFirst) : 0.f;
    if (mLineFirst > 0 && before < beside)
    {
        mLineFirst = ending(beside, mLineCursor);
    }
    else if (before > width - (mLineCursor < size ? beside : 0.f))
    {
        mLineFirst = llmin(ending(mLineCursor < size ? width - beside : width, mLineCursor), ending(width, size));
    }
}

// The text being typed, above the suggestions: the line the cursor is in.
void LLVRKeyboard::drawText(bool paste_hover) const
{
    const LLColor4 text_color(0.93f, 0.94f, 0.96f, 1.f);
    const LLRectf row = lineRect(mCanPaste);
    roundedRect(row, KEY_RADIUS, LLColor4(0.04f, 0.045f, 0.055f, 1.f));
    F32 left = 0.f, width = 0.f;
    const LLFontGL* font = lineFont(mCanPaste, left, width);
    if (!font)
    {
        return;
    }
    font->render(mLine, mLineFirst, left, row.getCenterY() / LLFontGL::sScaleY, text_color, LLFontGL::LEFT, LLFontGL::VCENTER,
                 LLFontGL::NORMAL, LLFontGL::NO_SHADOW, S32_MAX, (S32)width);
    const F32 cursor = (left + font->getWidthF32(mLine.c_str(), mLineFirst, mLineCursor - mLineFirst)) * LLFontGL::sScaleX;
    roundedRect(LLRectf(cursor, row.mTop - 5.f, cursor + 3.f, row.mBottom + 5.f), 1.f, LLColor4(0.3f, 0.6f, 1.f, 1.f));
    if (mCanPaste)
    {
        const LLRectf key = pasteRect();
        roundedRect(key, KEY_RADIUS, paste_hover ? LLColor4(0.28f, 0.47f, 0.82f, 1.f) : LLColor4(0.16f, 0.17f, 0.2f, 1.f));
        // A clipboard, the same in every language (Sinan: a word in CosyVR's on a keyboard in another confused).
        const F32 cx = key.getCenterX(), cy = key.getCenterY() - 1.f;
        stroke({ { cx - 10.f, cy - 13.f }, { cx + 10.f, cy - 13.f }, { cx + 10.f, cy + 11.f }, { cx - 10.f, cy + 11.f } }, 2.5f, text_color, true);
        roundedRect(LLRectf(cx - 6.f, cy + 15.f, cx + 6.f, cy + 7.f), 2.f, text_color);
        stroke({ { cx - 5.f, cy + 1.f }, { cx + 5.f, cy + 1.f } }, 2.f, text_color);
        stroke({ { cx - 5.f, cy - 5.f }, { cx + 5.f, cy - 5.f } }, 2.f, text_color);
    }
}

void LLVRKeyboard::draw(const Hit hover[2], const LLColor4& trail) const
{
    auto hovered = [&](const Hit& hit) { return hover[0] == hit || hover[1] == hit; };
    const LLColor4 text_color(0.93f, 0.94f, 0.96f, 1.f);
    const LLColor4 hover_color(0.28f, 0.47f, 0.82f, 1.f);

    roundedRect(LLRectf(4.f, height() - 4.f, WIDTH - 4.f, BODY_BOTTOM), BODY_RADIUS, LLColor4(0.09f, 0.1f, 0.12f, 0.96f));
    if (height() > HEIGHT)
    {
        drawText(hovered({ PASTE, -1 }));
    }

    for (S32 slot = 0; slot < 3; ++slot)
    {
        const LLRectf r = suggestionRect(slot);
        if (!mSuggestions[slot].empty() && hovered({ SUGGESTION, slot }))
        {
            roundedRect(r, KEY_RADIUS, hover_color);
        }
        if (slot > 0)
        {
            roundedRect(LLRectf(r.mLeft - 1.f, r.mTop - 14.f, r.mLeft + 1.f, r.mBottom + 14.f), 1.f, LLColor4(1.f, 1.f, 1.f, 0.18f));
        }
        if (!mSuggestions[slot].empty())
        {
            label(mSuggestions[slot], r.getCenterX(), r.getCenterY(), text_color);
        }
    }

    const std::vector<KeyBox>& boxes = keyBoxes(mPage);
    for (size_t i = 0; i < boxes.size(); ++i)
    {
        const KeyDef& key = boxes[i].def;
        const LLRectf& box = boxes[i].rect;
        const LLRectf r(box.mLeft + KEY_GAP, box.mTop - KEY_GAP, box.mRight - KEY_GAP, box.mBottom + KEY_GAP);
        LLColor4 color = key.action == TEXT || key.action == SPACE ? LLColor4(0.23f, 0.25f, 0.28f, 1.f)
                                                                     : LLColor4(0.16f, 0.17f, 0.2f, 1.f);
        if (key.action == ENTER)
        {
            color = LLColor4(0.1f, 0.42f, 0.9f, 1.f);
        }
        if (hovered({ KEY, (S32)i }))
        {
            color = key.action == ENTER ? LLColor4(0.3f, 0.6f, 1.f, 1.f) : hover_color;
        }
        roundedRect(r, KEY_RADIUS, color);

        if (key.action == TEXT || key.action == PAGE || key.action == LANGUAGE)
        {
            LLWString text = utf8str_to_wstring(key.text);
            if (key.action == TEXT && mPage == 0 && text.size() == 1 && (mShift || mCapsLock))
            {
                text[0] = upper(text[0]);
            }
            label(text, r.getCenterX(), r.getCenterY(), text_color);
        }
        else if (key.action == SPACE)
        {
            roundedRect(LLRectf(r.getCenterX() - UNIT, r.mBottom + UNIT * 0.32f, r.getCenterX() + UNIT, r.mBottom + UNIT * 0.26f),
                        2.f, LLColor4(1.f, 1.f, 1.f, 0.25f));
        }
        else
        {
            drawIcon(key.action, r.getCenterX(), r.getCenterY(), UNIT * 0.28f, mShift || mCapsLock, mCapsLock, text_color);
        }
    }

    const bool handle_hover = hovered({ HANDLE, -1 });
    roundedRect(LLRectf(WIDTH / 2.f - HANDLE_HALF, HANDLE_TOP, WIDTH / 2.f + HANDLE_HALF, HANDLE_BOTTOM), 11.f,
                handle_hover ? LLColor4(0.95f, 0.95f, 0.97f, 0.95f) : LLColor4(0.75f, 0.77f, 0.8f, 0.8f));

    // The swipe trail, over the keys, along a smooth curve (see smoothTrail()): it thins and
    // fades as it ages, smoothly along its length, so it grows at the laser and dies away from
    // where it began. One band without joints, round at the laser's end: the square caps over
    // the joints of separate stretches showed their corners.
    if ((!mSwiping || mSwipeSure) && mTrail.size() > 1)
    {
        const F64 now = LLFrameTimer::getElapsedSeconds();
        const std::vector<TrailPoint> curve = smoothTrail(mTrail);
        auto vertex = [](const LLVector2& at, const LLColor4& colour)
        {
            gGL.color4fv(colour.mV);
            gGL.vertex2f(at.mV[VX], at.mV[VY]);
        };
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.begin(LLRender::TRIANGLES);
        LLVector2 last_left, last_right, across;
        LLColor4 colour = trail, last_colour;
        F32 half = 0.f;
        for (size_t i = 0; i < curve.size(); ++i)
        {
            const F32 life = llmax(1.f - (F32)(now - curve[i].time) / TRAIL_LIFE, 0.f);
            const LLVector2 along = curve[llmin(i + 1, curve.size() - 1)].pos - curve[i ? i - 1 : 0].pos;
            across.set(-along.mV[VY], along.mV[VX]);
            across.normalize();
            half = 2.f + 6.f * life; // as wide as 4 to 16 pixels
            colour.mV[VALPHA] = trail.mV[VALPHA] * life;
            LLVector2 left = curve[i].pos + across * half, right = curve[i].pos - across * half;
            // In a turn tighter than the band is wide, the inside edge would go back and fold
            // the band over itself, a small bow tie: it waits at the corner instead.
            if (i > 0 && (left - last_left) * along < 0.f)
            {
                left = last_left;
            }
            if (i > 0 && (right - last_right) * along < 0.f)
            {
                right = last_right;
            }
            if (i > 0 && (colour.mV[VALPHA] > 0.f || last_colour.mV[VALPHA] > 0.f))
            {
                vertex(last_left, last_colour);
                vertex(last_right, last_colour);
                vertex(right, colour);
                vertex(last_left, last_colour);
                vertex(right, colour);
                vertex(left, colour);
            }
            last_left = left;
            last_right = right;
            last_colour = colour;
        }
        if (colour.mV[VALPHA] > 0.f)
        {
            const LLVector2 end = curve.back().pos, ahead(across.mV[VY], -across.mV[VX]);
            const S32 STEPS = 8;
            for (S32 k = 0; k < STEPS; ++k)
            {
                const F32 a0 = F_PI * k / STEPS, a1 = F_PI * (k + 1) / STEPS;
                vertex(end, colour);
                vertex(end + (across * cosf(a0) + ahead * sinf(a0)) * half, colour);
                vertex(end + (across * cosf(a1) + ahead * sinf(a1)) * half, colour);
            }
        }
        gGL.end();
    }
}

bool LLVRKeyboard::swipeStart(const Hit& hit, S32 x, S32 y)
{
    static LLCachedControl<bool> swipe(gSavedSettings, "CosyVRSwipeTyping", true);
    const std::vector<KeyBox>& boxes = keyBoxes(mPage);
    if (!swipe || mPage != 0 || hit.part != KEY || hit.index < 0 || hit.index >= (S32)boxes.size())
    {
        return false;
    }
    const KeyDef& key = boxes[hit.index].def;
    const LLWString text = utf8str_to_wstring(key.text);
    if (key.action != TEXT || text.size() != 1 || !isLetter(text[0]))
    {
        return false;
    }
    mSwiping = true;
    mSwipeSure = false;
    mSwipeKey = hit;
    mSwipeLeftKey = false;
    mSwipeLength = 0.f;
    mSwipeStarted = LLFrameTimer::getElapsedSeconds();
    mSwipePath.assign(1, LLVector2((F32)x, (F32)y));
    mTrail.assign(1, { mSwipePath[0], LLFrameTimer::getElapsedSeconds() });
    return true;
}

void LLVRKeyboard::swipeMove(S32 x, S32 y)
{
    const LLVector2 point((F32)x, (F32)y);
    if (!mSwiping || dist_vec(point, mSwipePath.back()) < SWIPE_POINT_STEP)
    {
        return;
    }
    mSwipeLength += dist_vec(point, mSwipePath.back());
    mSwipePath.push_back(point);
    const F64 now = LLFrameTimer::getElapsedSeconds();
    mTrail.push_back({ point, now });
    mSwipeLeftKey = mSwipeLeftKey || !(hitAt(x, y) == mSwipeKey);
    mSwipeSure = mSwipeSure || (mSwipeLeftKey && mSwipeLength >= SWIPE_MIN_PATH * UNIT && now - mSwipeStarted >= SWIPE_MIN_TIME);
}

void LLVRKeyboard::swipeEnd()
{
    if (!mSwiping)
    {
        return;
    }
    mSwiping = false;
    if (!mSwipeSure) // a tap: the letter alone
    {
        mTrail.clear();
        press(mSwipeKey);
        return;
    }
    LLWString words[3];
    const S32 found = swipeWords(mSwipePath, words);
    if (found == 0)
    {
        return; // no known word goes that way; the trail fades
    }
    // In the case shift asks for, as the suggestions are.
    for (LLWString& word : words)
    {
        for (size_t c = 0; c < word.size(); ++c)
        {
            if (mCapsLock || (mShift && c == 0))
            {
                word[c] = upper(word[c]);
            }
        }
    }
    // A space before it when it would run into the word before the cursor.
    LLWString text;
    S32 cursor = 0;
    const bool after_word = focusedText(text, cursor) && cursor > 0 && cursor <= (S32)text.size() && isLetter(text[cursor - 1]);
    if (after_word)
    {
        type(LLWString(1, ' '));
    }
    mSwiped = words[0] + LLWString(1, ' ');
    type(mSwiped);
    mSwipeOthers[0] = words[1];
    mSwipeOthers[1] = words[2];
    if (learnsHere())
    {
        const std::string key = wordKey(words[0]);
        mTyped[sLayout].words[key] += 1;
        if (!mPrevious.empty() && !after_word)
        {
            mTyped[sLayout].pairs[mPrevious + ' ' + key] += 1;
        }
        mTypedDirty = true;
    }
    mShift = mCapsLock;
}

S32 LLVRKeyboard::swipeWords(const std::vector<LLVector2>& path, LLWString out[3]) const
{
    // Where each letter of the layout is.
    std::map<llwchar, LLVector2> centres;
    for (const KeyBox& box : keyBoxes(0))
    {
        const LLWString text = utf8str_to_wstring(box.def.text);
        if (box.def.action == TEXT && text.size() == 1 && isLetter(text[0]))
        {
            centres[lower(text[0])] = LLVector2(box.rect.getCenterX(), box.rect.getCenterY());
        }
    }
    if (path.size() < 2)
    {
        return 0;
    }
    const std::vector<LLVector2> drawn = resample(path, SWIPE_SAMPLES);

    // How often each word was seen, raised when it followed the previous word (as the
    // suggestions count).
    std::map<std::string, F32> seen;
    const Learned& typed = inLayout(mTyped);
    for (const Learned* learned : { &inLayout(mLog), &typed })
    {
        const U32 weight = learned == &typed ? TYPED_WEIGHT : 1;
        for (const auto& word : learned->words)
        {
            seen[word.first] += (F32)(word.second * weight);
        }
        if (!mPrevious.empty())
        {
            const std::string prefix = mPrevious + ' ';
            withPrefix(learned->pairs, prefix, [&](const std::string& key, U32 count)
                       { seen[key.substr(prefix.size())] += (F32)(count * weight * PAIR_WEIGHT); });
        }
    }
    for (const auto& word : mDictionary)
    {
        seen[word.first] += dictionaryWeight(word.second);
    }

    std::vector<std::pair<F32, LLWString>> ranked;
    for (const auto& entry : seen)
    {
        const LLWString word = utf8str_to_wstring(entry.first);
        if (word.size() < 2)
        {
            continue;
        }
        std::vector<LLVector2> keys;
        bool known = true;
        for (llwchar c : word)
        {
            const auto it = centres.find(c);
            known = known && it != centres.end();
            if (!known)
            {
                break;
            }
            if (keys.empty() || keys.back() != it->second) // a doubled letter is one key
            {
                keys.push_back(it->second);
            }
        }
        // It begins on the key pressed and ends near where the laser let go.
        if (!known || dist_vec(keys.front(), path.front()) > UNIT * 0.75f || dist_vec(keys.back(), path.back()) > UNIT * 1.5f)
        {
            continue;
        }
        const std::vector<LLVector2> ideal = resample(keys, SWIPE_SAMPLES);
        F32 apart = 0.f;
        for (S32 i = 0; i < SWIPE_SAMPLES; ++i)
        {
            apart += dist_vec(drawn[i], ideal[i]);
        }
        apart /= SWIPE_SAMPLES * UNIT;
        if (apart < SWIPE_MOST_APART)
        {
            ranked.emplace_back(logf(1.f + entry.second) - SWIPE_SHAPE_WEIGHT * apart * apart, word);
        }
    }
    const size_t count = llmin(ranked.size(), (size_t)3);
    std::partial_sort(ranked.begin(), ranked.begin() + count, ranked.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < count; ++i)
    {
        out[i] = ranked[i].second;
    }
    return (S32)count;
}

LLVRKeyboard::EPress LLVRKeyboard::press(const Hit& hit, S32 x)
{
    if (hit.part == LINE)
    {
        F32 left = 0.f, width = 0.f;
        if (const LLFontGL* font = lineFont(mCanPaste, left, width))
        {
            setFocusedCursor(mLineStart + mLineFirst
                             + font->charFromPixelOffset(mLine.c_str(), mLineFirst, x / LLFontGL::sScaleX - left, width));
        }
        return TYPED;
    }
    if (hit.part == PASTE)
    {
        LLEditMenuHandler* field = focusedField();
        if (field && field->canPaste())
        {
            mSwiped.clear();
            mContext.clear();
            gKeyboard->setCurrentKey(KEY_NONE); // see sendKey()
            field->paste();
        }
        return TYPED;
    }
    if (hit.part == SUGGESTION && hit.index >= 0 && hit.index < 3 && !mSuggestions[hit.index].empty())
    {
        // Replace the word the cursor is in by the suggestion, as typed keys would: all of it,
        // the letters after the cursor too; just after a swipe, the word it typed (see update()).
        const LLWString word = mSuggestions[hit.index];
        const bool swiped = !mSwiped.empty(); // the word before the cursor is then the one replaced
        size_t typed = swiped ? mSwiped.size() : mWord.size();
        mSwiped.clear();
        mContext.clear();
        LLWString text;
        S32 cursor = 0;
        const LLEditMenuHandler* field = focusedField();
        if (field && field->canDeselect()) // text is selected: the first backspace takes that, not a letter
        {
            sendKey(KEY_BACKSPACE);
            typed = focusedText(text, cursor) ? wordBefore(text, cursor).size() : 0;
        }
        else if (!swiped && mWordRest > 0 && focusedText(text, cursor))
        {
            setFocusedCursor(cursor + mWordRest);
            typed += mWordRest;
        }
        for (size_t i = 0; i < typed; ++i)
        {
            sendKey(KEY_BACKSPACE);
        }
        type(word);
        if (focusedText(text, cursor) && cursor < (S32)text.size() && text[cursor] == ' ')
        {
            setFocusedCursor(cursor + 1); // in the middle of a text the space is there
        }
        else if (cursor >= (S32)text.size() || utf8str_to_wstring(".,;:!?)").find(text[cursor]) == LLWString::npos) // none before these
        {
            type(LLWString(1, ' '));
        }
        if (learnsHere())
        {
            const std::string key = wordKey(word);
            mTyped[sLayout].words[key] += 1;
            if (!mPrevious.empty() && !swiped)
            {
                mTyped[sLayout].pairs[mPrevious + ' ' + key] += 1;
            }
            mTypedDirty = true;
        }
        mShift = mCapsLock;
        return TYPED;
    }
    const std::vector<KeyBox>& boxes = keyBoxes(mPage);
    if (hit.part != KEY || hit.index < 0 || hit.index >= (S32)boxes.size())
    {
        return TYPED;
    }
    const KeyDef& key = boxes[hit.index].def;
    switch (key.action)
    {
    case TEXT:
    {
        LLWString text = utf8str_to_wstring(key.text);
        if (mPage == 0 && text.size() == 1 && (mShift || mCapsLock))
        {
            text[0] = upper(text[0]);
            mShift = mCapsLock; // shift is for one letter, caps lock stays
        }
        type(text);
        break;
    }
    case SPACE:
        type(LLWString(1, ' '));
        break;
    case BACKSPACE:
        sendKey(KEY_BACKSPACE);
        return REPEATS;
    case ENTER:
    {
        LLWString text;
        S32 cursor = 0;
        if (focusedText(text, cursor) && learnsHere() && !channelCommand(text))
        {
            learnText(text, 1); // what the user writes is what they will write again
            saveTyped();
        }
        sendKey(KEY_RETURN);
        break;
    }
    case SHIFT:
        // Once for one capital, twice for caps lock, a third time off.
        if (!mShift && !mCapsLock)
        {
            mShift = true;
        }
        else if (!mCapsLock)
        {
            mCapsLock = true;
        }
        else
        {
            mShift = mCapsLock = false;
        }
        break;
    case PAGE:
        mPage = 1 - mPage;
        break;
    case HIDE:
        gFocusMgr.setKeyboardFocus(nullptr);
        break;
    case GEAR:
        return SETTINGS;
    case LANGUAGE:
        nextLanguage();
        break;
    case GAP:
        break;
    }
    return TYPED;
}

void LLVRKeyboard::type(const LLWString& text)
{
    gKeyboard->setCurrentKey(KEY_NONE); // not a backspace sent before, see sendKey()
    for (llwchar c : text)
    {
        gViewerWindow->handleUnicodeChar(c, MASK_NONE);
    }
}

void LLVRKeyboard::learnText(const LLWString& text, U32 weight)
{
    countText(text, mTyped[sLayout], weight);
    mTypedDirty = true;
}

// To TYPED_FILE, when it changed: not before the file was read (it would lose what it held),
// nor with word suggestions off.
void LLVRKeyboard::saveTyped()
{
    static LLCachedControl<bool> suggest(gSavedSettings, "CosyVRWordSuggestions", true);
    if (!mTypedDirty || !mTypedLoaded || !suggest || gDirUtilp->getLindenUserDir().empty())
    {
        return;
    }
    mTypedDirty = false;
    std::ofstream file(std::filesystem::path(ll_convert_string_to_wide(gDirUtilp->getExpandedFilename(LL_PATH_PER_SL_ACCOUNT, TYPED_FILE))),
                       std::ios::binary | std::ios::trunc);
    file << typedText(mTyped);
}

U32 LLVRKeyboard::sForgotten = 0;

void LLVRKeyboard::forgetLearned()
{
    if (!gDirUtilp->getLindenUserDir().empty())
    {
        LLFile::remove(gDirUtilp->getExpandedFilename(LL_PATH_PER_SL_ACCOUNT, TYPED_FILE), ENOENT);
    }
    ++sForgotten; // the keyboard lets go of what it holds at its next update()
}

void LLVRKeyboard::reset()
{
    mPage = 0;
    mShift = mCapsLock = mSwiping = false;
    mTrail.clear();
    mSwiped.clear();
    mConversation.reset();
    saveTyped();
}

// Each conversation in the language it is written in (Sinan: English to one friend, Turkish to
// another, without changing the layout every time). As the keyboard comes up in a conversation,
// or the focus goes to another: the layout last chosen there with the language key; before any
// was, the one its messages are in, by the word lists; otherwise the usual layout, as in fields
// of no conversation. Never while one writes: the keys would move under the laser.
void LLVRKeyboard::followConversation()
{
    const std::vector<const LLVRLanguage::Language*> keyboards = LLVRLanguage::keyboards();
    std::string codes;
    for (const LLVRLanguage::Language* keyboard : keyboards)
    {
        codes += keyboard->code + ',';
    }
    if (keyboards.size() > 1 && codes != sGuessFor && !sGuessLoading.valid())
    {
        sGuessFor = codes;
        sGuessLoading = std::async(std::launch::async, loadGuess, wordLists(keyboards));
    }
    if (sGuessLoading.valid() && sGuessLoading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        sGuess = sGuessLoading.get();
    }
    const Conversation here = conversation();
    if (mConversation && *mConversation == here.key)
    {
        return;
    }
    const LLSD kept = gSavedPerAccountSettings.getLLSD(CONVERSATION_KEYBOARDS);
    sChosen = here.key.empty() ? std::string() : kept[here.key].asString();
    if (std::none_of(keyboards.begin(), keyboards.end(), [](const LLVRLanguage::Language* keyboard) { return keyboard->code == sChosen; }))
    {
        sChosen.clear();
        if (here.session.notNull() && keyboards.size() > 1)
        {
            if (sGuessLoading.valid())
            {
                return; // again once the word lists are read, a moment after the first time
            }
            sChosen = sessionLanguage(here.session, LLVRLanguage::keyboard().code);
        }
    }
    mConversation = here.key;
}

// The language key: the next of the user's languages, in this conversation from now on.
void LLVRKeyboard::nextLanguage()
{
    const std::vector<const LLVRLanguage::Language*> keyboards = LLVRLanguage::keyboards();
    const auto now = std::find_if(keyboards.begin(), keyboards.end(), [](const LLVRLanguage::Language* keyboard) { return keyboard->code == sLayout; });
    sChosen = (now == keyboards.end() || now + 1 == keyboards.end() ? keyboards.front() : *(now + 1))->code;
    mSwiped.clear(); // its other words are the last language's
    mContext.clear();
    mConversation = conversation().key;
    if (!mConversation->empty())
    {
        LLSD kept = gSavedPerAccountSettings.getLLSD(CONVERSATION_KEYBOARDS);
        kept[*mConversation] = sChosen;
        gSavedPerAccountSettings.setLLSD(CONVERSATION_KEYBOARDS, kept);
    }
}

void LLVRKeyboard::update()
{
    static LLCachedControl<bool> suggest(gSavedSettings, "CosyVRWordSuggestions", true);
    static LLCachedControl<bool> swipe(gSavedSettings, "CosyVRSwipeTyping", true);
    if (mForgotten != sForgotten) // see forgetLearned(); the logs teach it again at the next login
    {
        mForgotten = sForgotten;
        mLog.clear();
        mTyped.clear();
        mTypedDirty = false;
        mContext.clear();
    }
    followConversation();
    keyBoxes(0); // sLayout
    if ((suggest || swipe) && !mLoadStarted) // swipe typing finds its words there too
    {
        const std::string dir = gDirUtilp->getPerAccountChatLogsDir();
        const std::set<std::string> own = ownNames();
        if (!dir.empty() && !own.empty() && !gDirUtilp->getLindenUserDir().empty()) // empty until logged in
        {
            mLoadStarted = true;
            mLoadForgotten = sForgotten;
            std::vector<const LLVRLanguage::Language*> languages; // all with a keyboard
            for (const LLVRLanguage::Language& entry : LLVRLanguage::all())
            {
                if (!entry.keyboard.empty())
                {
                    languages.push_back(&entry);
                }
            }
            mLoading = std::async(std::launch::async, loadLog, dir, own, gDirUtilp->getExpandedFilename(LL_PATH_PER_SL_ACCOUNT, TYPED_FILE),
                                  wordLists(languages), LLVRLanguage::keyboard().code);
        }
    }
    if ((suggest || swipe) && sLayout != mDictionaryCode && !mDictionaryLoading.valid()) // again when the layout changes
    {
        mDictionaryCode = sLayout;
        mDictionaryLoading = std::async(std::launch::async, loadDictionary, wordList(sLayout));
    }
    if (mDictionaryLoading.valid() && mDictionaryLoading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        mDictionary = mDictionaryLoading.get();
        mContext.clear();
    }
    if (mLoading.valid() && mLoading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        const std::pair<by_language_t, by_language_t> loaded = mLoading.get();
        mTypedLoaded = true;
        if (mLoadForgotten == sForgotten) // nothing read before a forget comes back
        {
            mLog = loaded.first;
            for (const auto& language : loaded.second) // with what was typed meanwhile
            {
                Learned& typed = mTyped[language.first];
                for (const auto& word : language.second.words)
                {
                    typed.words[word.first] += word.second;
                }
                for (const auto& pair : language.second.pairs)
                {
                    typed.pairs[pair.first] += pair.second;
                }
            }
        }
        mContext.clear(); // suggest again with what the logs said
    }

    // The word before the text cursor, and the one before that in the same sentence.
    LLWString text;
    S32 cursor = 0;
    mWord.clear();
    mWordRest = 0;
    mPrevious.clear();
    mLine.clear();
    mLineCursor = mLineStart = 0;
    const bool focused = focusedText(text, cursor);
    if (focused)
    {
        const size_t at = llclamp(cursor, 0, (S32)text.size());
        const size_t before = at > 0 ? text.rfind('\n', at - 1) : LLWString::npos;
        const size_t start = before == LLWString::npos ? 0 : before + 1;
        mLine = text.substr(start, text.find('\n', at) - start); // to the end when there is none
        mLineCursor = (S32)(at - start);
        mLineStart = (S32)start;
    }
    const LLEditMenuHandler* field = focusedField();
    mCanPaste = field && field->canPaste();
    scrollLine();
    if (suggest && focused)
    {
        mWord = wordBefore(text, cursor);
        // The letters after the cursor are the same word's; not when it was put in front of a
        // word, or a space was typed there: what is typed next, or picked, is a new one. With
        // the letters before it deleted, it is still in the word it was in.
        const S32 after = (S32)text.size() - cursor;
        if (after != mAfter || (mWord.empty() && cursor > mBefore))
        {
            mInFront = mWord.empty();
        }
        mAfter = after;
        mBefore = cursor;
        mWordRest = mInFront ? 0 : lettersAfter(text, cursor);
        const S32 start = llclamp(cursor, 0, (S32)text.size()) - (S32)mWord.size();
        S32 before = start;
        while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == ','))
        {
            --before;
        }
        S32 first = before;
        while (first > 0 && isLetter(text[first - 1]))
        {
            --first;
        }
        if (before < start && first < before && before - first <= 24)
        {
            mPrevious = wordKey(text.substr(first, before - first));
        }
    }
    const std::string context = mPrevious + '|' + wordKey(mWord) + (mShift || mCapsLock ? "^" : "") + sLayout;
    if (context != mContext)
    {
        mContext = context;
        refreshSuggestions();
    }

    // Just after a swipe, while the word it typed is still just before the cursor, the other
    // words it may have meant are offered in its place.
    if (!mSwiped.empty())
    {
        const S32 length = (S32)mSwiped.size();
        if (focusedText(text, cursor) && cursor >= length && cursor <= (S32)text.size()
            && text.compare(cursor - length, length, mSwiped) == 0)
        {
            mSuggestions[0] = mSwipeOthers[0];
            mSuggestions[1] = mSwipeOthers[1];
            mSuggestions[2].clear();
        }
        else
        {
            mSwiped.clear();
            mContext.clear(); // the usual suggestions come back
        }
    }
}

// The three likeliest words: ones that the word being typed begins, raised when they were
// seen after the previous word; with nothing typed yet, those seen after the previous word.
void LLVRKeyboard::refreshSuggestions()
{
    for (LLWString& suggestion : mSuggestions)
    {
        suggestion.clear();
    }
    const std::string word = wordKey(mWord);
    if (word.empty() && mPrevious.empty())
    {
        return;
    }
    std::map<std::string, F32> scores;
    const Learned& typed = inLayout(mTyped);
    for (const Learned* learned : { &inLayout(mLog), &typed })
    {
        const U32 weight = learned == &typed ? TYPED_WEIGHT : 1;
        if (!word.empty())
        {
            withPrefix(learned->words, word, [&](const std::string& key, U32 count)
                       { if (key.size() > word.size()) scores[key] += (F32)(count * weight); });
        }
        if (!mPrevious.empty())
        {
            const std::string prefix = mPrevious + ' ';
            withPrefix(learned->pairs, prefix + word, [&](const std::string& key, U32 count)
                       { if (key.size() > prefix.size() + word.size()) scores[key.substr(prefix.size())] += (F32)(count * weight * PAIR_WEIGHT); });
        }
    }
    if (!word.empty())
    {
        withPrefix(mDictionary, word, [&](const std::string& key, U32 rank)
                   { if (key.size() > word.size()) scores[key] += dictionaryWeight(rank); });
    }
    std::vector<std::pair<F32, std::string>> ranked;
    for (const auto& score : scores)
    {
        ranked.emplace_back(score.second, score.first);
    }
    const size_t count = llmin(ranked.size(), (size_t)3);
    std::partial_sort(ranked.begin(), ranked.begin() + count, ranked.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
    // In the case typed so far; a next word in the case shift asks for.
    bool capital = mShift || mCapsLock, all_capitals = mCapsLock;
    if (!mWord.empty())
    {
        capital = upper(mWord[0]) == mWord[0] && lower(mWord[0]) != mWord[0];
        all_capitals = capital && mWord.size() > 1 && upper(mWord[1]) == mWord[1] && lower(mWord[1]) != mWord[1];
    }
    for (size_t i = 0; i < count; ++i)
    {
        LLWString suggestion = utf8str_to_wstring(ranked[i].second);
        for (size_t c = 0; c < suggestion.size(); ++c)
        {
            if (all_capitals || (capital && c == 0))
            {
                suggestion[c] = upper(suggestion[c]);
            }
        }
        mSuggestions[i] = suggestion;
    }
}

// Runs once when VR is switched on.
void LLVRKeyboard::selfCheck()
{
    // Every layout fills its rows, with letters not too narrow to hit, and the keys stay
    // clear of the suggestion bar.
    for (const std::vector<KeyDef>& row : SYMBOL_ROWS)
    {
        llassert_always(fabsf(rowWidth(row) - 13.f) < 0.01f);
    }
    for (const LLVRLanguage::Language& language : LLVRLanguage::all())
    {
        for (const std::string& code : { std::string(), language.code }) // without and with the language key
        {
            for (const std::vector<KeyDef>& row : letterRows(language.keyboard, code))
            {
                llassert_always(fabsf(rowWidth(row) - 13.f) < 0.01f);
                for (const KeyDef& key : row)
                {
                    llassert_always(key.action != TEXT || key.width > 0.8f);
                }
            }
        }
    }
    llassert_always(KEYS_TOP < SUGGEST_BOTTOM && KEYS_TOP - 4.f * UNIT > BODY_BOTTOM);
    // The line of text stays on the body, and with the suggestions takes 1.5 times their height.
    llassert_always(TEXT_TOP < HEIGHT + TEXT_ROW - 4 && TEXT_TOP - SUGGEST_BOTTOM <= 1.5f * (SUGGEST_TOP - SUGGEST_BOTTOM));

    // The word the cursor is in, on both sides of it.
    const LLWString words = utf8str_to_wstring("bug\xC3\xBCn, geldi");
    llassert_always(wordBefore(words, 3).size() == 3 && lettersAfter(words, 3) == 2 && lettersAfter(words, 5) == 0
                    && wordBefore(words, 7).empty() && lettersAfter(words, 7) == 5 && lettersAfter(words, 12) == 0);

    // Case mapping both ways, Turkish i included, and words split on anything but letters.
    const bool turkic = sTurkic;
    sTurkic = true;
    llassert_always(upper('i') == 0x130 && upper(0x131) == 'I' && lower(0x130) == 'i' && lower('I') == 0x131);
    llassert_always(upper(0x15F) == 0x15E && lower(0xC7) == 0xE7);
    sTurkic = false;
    llassert_always(upper('i') == 'I' && lower('I') == 'i' && upper(0x439) == 0x419 && lower(0x141) == 0x142);
    llassert_always(isLetter(0x259) && isLetter(0x44F) && !isLetter('3') && !isLetter(','));
    sTurkic = turkic;
    Learned learned;
    LLWString from;
    countText(logMessage(utf8str_to_wstring("[2026/11/20 21:03]  Ali Resident: Merhaba, merhaba d\xC3\xBCnya! a"), &from), learned, 1);
    llassert_always(wstring_to_utf8str(from) == "Ali Resident");
    logMessage(utf8str_to_wstring("[2026/11/20 21:03]  Second Life closed the door"), &from);
    llassert_always(from.empty());
    // Only conversations with one other avatar and the nearby chat are read.
    llassert_always(logKind("1atesbocegi") == PRIVATE_LOG && logKind("first.last-2026-11") == PRIVATE_LOG && logKind("chat") == NEARBY_LOG
                    && logKind("chat-2026-11-28") == NEARBY_LOG && logKind("Green Tech (group)") == OTHER_LOG
                    && logKind("Burka666 Conference hash597394a0-9982-766d-27b8-c75560213b9a") == OTHER_LOG);
    llassert_always(channelCommand(utf8str_to_wstring("/1 menu")) && channelCommand(utf8str_to_wstring("/-5 on"))
                    && !channelCommand(utf8str_to_wstring("/me waves")) && !channelCommand(utf8str_to_wstring("1 menu")));
    // The typed file reads back what was written, each language's apart; one from before that
    // (no "[code]") is sorted by the word lists.
    {
        by_language_t typed;
        typed["tr"].words["merhaba"] = 3;
        typed["tr"].words["d\xC3\xBCnya"] = 1;
        typed["tr"].pairs["merhaba d\xC3\xBCnya"] = 2;
        typed["en"].words["hello"] = 4;
        const by_language_t back = parseTyped(typedText(typed));
        llassert_always(back.size() == 2 && back.at("tr").words == typed["tr"].words && back.at("tr").pairs == typed["tr"].pairs
                        && back.at("en").words == typed["en"].words);

        LanguageGuess guess;
        guess.add("en", { { "hello", 0 }, { "there", 1 }, { "no", 2 } });
        guess.add("tr", { { "merhaba", 0 }, { "d\xC3\xBCnya", 1 }, { "no", 30 } });
        guess.add("az", { { "merhaba", 0 }, { "d\xC3\xBCnya", 1 }, { "no", 30 } });
        by_language_t old = parseTyped("3 merhaba\n1 d\xC3\xBCnya\n2 hello\n1 nbr\n2 merhaba d\xC3\xBCnya\n1 hello there\n");
        sortTyped(old, guess, "tr");
        llassert_always(old.size() == 2 && old["tr"].words.size() == 3 && old["tr"].words["nbr"] == 1 && old["tr"].pairs.size() == 1
                        && old["en"].words["hello"] == 2 && old["en"].pairs["hello there"] == 1);
        // A conversation's lines go where they belong, what could be either to its own language.
        by_language_t sorted;
        countByLanguage({ utf8str_to_wstring("Merhaba d\xC3\xBCnya"), utf8str_to_wstring("no"), utf8str_to_wstring("merhaba"),
                          utf8str_to_wstring("hello there") }, guess, "en", sorted);
        llassert_always(sorted.size() == 2 && sorted["tr"].words.size() == 3 && sorted["tr"].words["no"] == OWN_WEIGHT
                        && sorted["en"].words.size() == 2);
        countByLanguage({ utf8str_to_wstring("m\xC9\x99n"), utf8str_to_wstring("merhaba") }, guess, "en", sorted);
        llassert_always(sorted.size() == 3 && sorted["az"].words.size() == 2);
    }
    // One of the user's own words outweighs the language's commonest word in the word list.
    llassert_always(dictionaryWeight(0) < OWN_WEIGHT && dictionaryWeight(1000) < dictionaryWeight(999));
    llassert_always(learned.words.size() == 2 && learned.words["merhaba"] == 2 && learned.words["d\xC3\xBCnya"] == 1);
    llassert_always(learned.pairs.size() == 2 && learned.pairs["merhaba merhaba"] == 1 && learned.pairs["merhaba d\xC3\xBCnya"] == 1);

    // What lies where.
    LLVRKeyboard keyboard;
    const LLRectf first = keyBoxes(0)[0].rect;
    const Hit key = keyboard.hitAt((S32)first.getCenterX(), (S32)first.getCenterY());
    llassert_always(key.part == KEY && key.index == 0 && keyBoxes(0)[0].def.action == TEXT);
    llassert_always(keyboard.hitAt(WIDTH / 2, 20).part == HANDLE);
    llassert_always(keyboard.hitAt((S32)MARGIN + 10, (S32)SUGGEST_BOTTOM + 10).part == SUGGESTION);
    llassert_always(keyboard.hitAt(WIDTH + 5, 20).part == NONE);
    for (const bool paste : { true, false })
    {
        keyboard.mCanPaste = paste;
        llassert_always(height() == HEIGHT || keyboard.hitAt((S32)pasteRect().getCenterX(), (S32)TEXT_BOTTOM + 10).part == (paste ? PASTE : LINE));
        llassert_always(height() == HEIGHT || keyboard.hitAt((S32)MARGIN + 10, (S32)TEXT_BOTTOM + 10).part == LINE);
    }

    // Completion: most frequent first, in the case typed. Only this layout's language: "mermer"
    // was learned on another.
    keyboard.mTyped[sLayout].words["merhaba"] = 1;
    keyboard.mTyped[sLayout].words["merhem"] = 2;
    keyboard.mTyped["other"].words["mermer"] = keyboard.mLog["other"].words["mermer"] = 100;
    keyboard.mWord = utf8str_to_wstring("Mer");
    keyboard.refreshSuggestions();
    llassert_always(wstring_to_utf8str(keyboard.mSuggestions[0]) == "Merhem" && wstring_to_utf8str(keyboard.mSuggestions[1]) == "Merhaba"
                    && keyboard.mSuggestions[2].empty());
    // The word list fills in after them, its commoner word first.
    keyboard.mDictionary = { { "mercimek", 5000 }, { "merkez", 40 }, { "merhem", 0 } };
    keyboard.refreshSuggestions();
    llassert_always(wstring_to_utf8str(keyboard.mSuggestions[0]) == "Merhem" && wstring_to_utf8str(keyboard.mSuggestions[1]) == "Merhaba"
                    && wstring_to_utf8str(keyboard.mSuggestions[2]) == "Merkez");
    keyboard.mDictionary.clear();

    // The next word: what followed the previous one, before what is merely frequent.
    const std::string nasilsin = "nas\xC4\xB1ls\xC4\xB1n";
    keyboard.mLog[sLayout].words["nasa"] = 20;
    keyboard.mTyped[sLayout].pairs["merhaba " + nasilsin] = 3;
    keyboard.mTyped[sLayout].pairs["merhaba naber"] = 1;
    keyboard.mPrevious = "merhaba";
    keyboard.mWord.clear();
    keyboard.refreshSuggestions();
    llassert_always(wstring_to_utf8str(keyboard.mSuggestions[0]) == nasilsin && wstring_to_utf8str(keyboard.mSuggestions[1]) == "naber"
                    && keyboard.mSuggestions[2].empty());
    keyboard.mWord = utf8str_to_wstring("na");
    keyboard.refreshSuggestions();
    llassert_always(wstring_to_utf8str(keyboard.mSuggestions[0]) == nasilsin && wstring_to_utf8str(keyboard.mSuggestions[1]) == "naber"
                    && wstring_to_utf8str(keyboard.mSuggestions[2]) == "nasa");

    // Swipe typing. A path's length spreads evenly over its points.
    const std::vector<LLVector2> even = resample({ LLVector2(0.f, 0.f), LLVector2(2.f, 0.f), LLVector2(10.f, 0.f) }, 3);
    llassert_always(even.size() == 3 && dist_vec(even[1], LLVector2(5.f, 0.f)) < 1e-4f && dist_vec(even[2], LLVector2(10.f, 0.f)) < 1e-4f);
    // On this layout: the top row's first and last letters, and the bottom row's first. A
    // path down to the bottom row and up to the top right finds the word going that way,
    // however much more often the straight one along the top row was seen; and the reverse.
    std::vector<const KeyBox*> top, bottom;
    for (const KeyBox& box : keyBoxes(0))
    {
        const LLWString text = utf8str_to_wstring(box.def.text);
        if (box.def.action == TEXT && text.size() == 1 && isLetter(text[0]) && box.rect.mTop > KEYS_TOP - 0.5f * UNIT)
        {
            top.push_back(&box);
        }
        else if (box.def.action == TEXT && text.size() == 1 && isLetter(text[0]) && box.rect.mTop < KEYS_TOP - 1.5f * UNIT)
        {
            bottom.push_back(&box);
        }
    }
    if (top.size() >= 2 && !bottom.empty())
    {
        auto centre = [](const KeyBox* box) { return LLVector2(box->rect.getCenterX(), box->rect.getCenterY()); };
        const LLWString first = utf8str_to_wstring(top.front()->def.text), last = utf8str_to_wstring(top.back()->def.text),
                        low = utf8str_to_wstring(bottom.front()->def.text);
        const LLWString bent = first + low + last, straight = first + last;
        keyboard.mPrevious.clear();
        keyboard.mTyped[sLayout].words[wordKey(bent)] = 1;
        keyboard.mTyped[sLayout].words[wordKey(straight)] = 50;
        LLWString found[3];
        llassert_always(keyboard.swipeWords(resample({ centre(top.front()), centre(bottom.front()), centre(top.back()) }, 40), found) >= 1
                        && wordKey(found[0]) == wordKey(bent));
        llassert_always(keyboard.swipeWords(resample({ centre(top.front()), centre(top.back()) }, 40), found) >= 1
                        && wordKey(found[0]) == wordKey(straight));
    }
    // The swipe trail's curve goes from the first point to the last, turns a little at a time
    // inside the corner the laser turned, and keeps to a straight path.
    struct Point { LLVector2 pos; F64 time; };
    const std::vector<Point> corner = { { { 0.f, 0.f }, 0.0 }, { { 40.f, 0.f }, 0.1 }, { { 40.f, 40.f }, 0.2 }, { { 40.f, 80.f }, 0.3 } };
    const std::vector<Point> curve = smoothTrail(corner);
    llassert_always(curve.size() > 10 && dist_vec(curve.front().pos, corner.front().pos) < 1e-4f && dist_vec(curve.back().pos, corner.back().pos) < 1e-4f);
    for (size_t i = 1; i < curve.size(); ++i)
    {
        const LLVector2& at = curve[i].pos;
        llassert_always(at.mV[VX] >= 0.f && at.mV[VX] <= 40.001f && at.mV[VY] >= -0.001f && at.mV[VY] <= 80.f && curve[i].time >= curve[i - 1].time);
        llassert_always(at.mV[VY] < 0.001f || at.mV[VX] > 20.f); // inside the corner
        if (i > 1)
        {
            LLVector2 before = curve[i - 1].pos - curve[i - 2].pos, now = at - curve[i - 1].pos;
            before.normalize();
            now.normalize();
            llassert_always(before * now > cosf(15.f * DEG_TO_RAD));
        }
    }
    for (const Point& point : smoothTrail(std::vector<Point>{ { { 0.f, 5.f }, 0.0 }, { { 30.f, 5.f }, 0.1 }, { { 50.f, 5.f }, 0.2 } }))
    {
        llassert_always(fabsf(point.pos.mV[VY] - 5.f) < 1e-4f);
    }
}
