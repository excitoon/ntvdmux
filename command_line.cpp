#include <command_line.h>

namespace
{

bool IsSpace(wchar_t value)
{
    return value == L' ' || value == L'\t';
}

const wchar_t * SkipSpace(const wchar_t * text)
{
    while (IsSpace(*text))
    {
        ++text;
    }
    return text;
}

class CommandBuffer
{
  public:
    CommandBuffer(wchar_t * output, size_t capacity) : next_(output), remaining_(capacity)
    {
        *next_ = L'\0';
    }

    bool Append(wchar_t value)
    {
        if (remaining_ <= 1)
        {
            return false;
        }
        *next_++ = value;
        *next_ = L'\0';
        --remaining_;
        return true;
    }

    bool Append(const wchar_t * begin, const wchar_t * end)
    {
        while (begin != end)
        {
            if (!Append(*begin++))
            {
                return false;
            }
        }
        return true;
    }

    bool Append(const wchar_t * text)
    {
        while (*text)
        {
            if (!Append(*text++))
            {
                return false;
            }
        }
        return true;
    }

  private:
    wchar_t * next_;
    size_t remaining_;
};

const wchar_t * ReadArgument(const wchar_t * text, CommandBuffer * output, bool require_closing_quote)
{
    bool quoted = false;
    while (*text && (quoted || !IsSpace(*text)))
    {
        const wchar_t * backslashes = text;
        while (*text == L'\\')
        {
            ++text;
        }

        const auto count = text - backslashes;
        const auto literal_count = *text == L'"' ? count / 2 : count;
        if (output && !output->Append(backslashes, backslashes + literal_count))
        {
            return nullptr;
        }

        if (*text == L'"')
        {
            const bool doubled_quote = quoted && text[1] == L'"';
            if (count % 2 != 0 || doubled_quote)
            {
                if (output && !output->Append(L'"'))
                {
                    return nullptr;
                }
                if (count % 2 == 0)
                {
                    ++text;
                }
            }
            else
            {
                quoted = !quoted;
            }
            ++text;
        }
        else if (count == 0)
        {
            if (output && !output->Append(*text))
            {
                return nullptr;
            }
            ++text;
        }
    }
    return quoted && require_closing_quote ? nullptr : text;
}

bool AppendQuoted(CommandBuffer & output, const wchar_t * text)
{
    if (!output.Append(L'"'))
    {
        return false;
    }
    while (*text)
    {
        if (*text == L'\\')
        {
            const wchar_t * backslashes = text;
            while (*text == L'\\')
            {
                ++text;
            }
            if (!output.Append(backslashes, text) ||
                ((!*text || *text == L'"') && !output.Append(backslashes, text)))
            {
                return false;
            }
        }
        else
        {
            if ((*text == L'"' && !output.Append(L'\\')) || !output.Append(*text++))
            {
                return false;
            }
        }
    }
    return output.Append(L'"');
}

bool TokenEquals(const wchar_t * begin, const wchar_t * end, const wchar_t * expected)
{
    while (begin != end && *begin == *expected)
    {
        ++begin;
        ++expected;
    }
    return begin == end && !*expected;
}

bool AppendLiteral(CommandBuffer & output, const wchar_t * begin, const wchar_t * end)
{
    while (begin != end)
    {
        const wchar_t value = *begin++;
        if (value == L'%')
        {
            if (begin == end || *begin++ != L'%')
            {
                return false;
            }
        }
        if (!output.Append(value))
        {
            return false;
        }
    }
    return true;
}

wchar_t FoldAscii(wchar_t value)
{
    return value >= L'A' && value <= L'Z' ? value + (L'a' - L'A') : value;
}

const wchar_t * SkipPrefix(const wchar_t * path, const wchar_t * prefix)
{
    while (*prefix)
    {
        if (FoldAscii(*path) != FoldAscii(*prefix))
        {
            return nullptr;
        }
        ++path;
        ++prefix;
    }
    return path;
}

bool IsPathSeparator(wchar_t value, bool allow_slash)
{
    return value == L'\\' || (allow_slash && value == L'/');
}

bool IsDrivePath(const wchar_t * path, bool allow_slash)
{
    const wchar_t drive = FoldAscii(*path);
    return drive >= L'a' && drive <= L'z' && path[1] == L':' && IsPathSeparator(path[2], allow_slash);
}

const wchar_t * ReadUncComponent(const wchar_t * path, bool allow_slash)
{
    const wchar_t * end = path;
    while (*end && !IsPathSeparator(*end, allow_slash))
    {
        const wchar_t value = *end++;
        if (value < 32 || value == L'<' || value == L'>' || value == L':' || value == L'"' ||
            value == L'/' || value == L'|' || value == L'?' || value == L'*')
        {
            return nullptr;
        }
    }
    if (path == end || TokenEquals(path, end, L".") || TokenEquals(path, end, L".."))
    {
        return nullptr;
    }
    return end;
}

bool IsUncPath(const wchar_t * path, bool allow_slash)
{
    const wchar_t * server_end = ReadUncComponent(path, allow_slash);
    return server_end && *server_end && ReadUncComponent(server_end + 1, allow_slash);
}

bool IsVolumePath(const wchar_t * path)
{
    const wchar_t * guid = SkipPrefix(path, L"Volume{");
    if (!guid)
    {
        return false;
    }
    for (size_t i = 0; i < 36; ++i)
    {
        const wchar_t value = FoldAscii(guid[i]);
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? value != L'-' : !((value >= L'0' && value <= L'9') || (value >= L'a' && value <= L'f')))
        {
            return false;
        }
    }
    return guid[36] == L'}' && guid[37] == L'\\';
}

} // namespace

bool ParseCommandLine(const wchar_t * command_line, wchar_t * target, size_t capacity, const wchar_t *& args)
{
    args = nullptr;
    if (!command_line || !target || !capacity)
    {
        return false;
    }

    // The program name uses quotes for grouping without backslash escapes.
    const wchar_t * text = SkipSpace(command_line);
    bool quoted = false;
    while (*text && (quoted || !IsSpace(*text)))
    {
        if (*text++ == L'"')
        {
            quoted = !quoted;
        }
    }
    CommandBuffer output(target, capacity);
    const wchar_t * end = ReadArgument(SkipSpace(text), &output, false);
    if (!end || !*target)
    {
        return false;
    }

    args = SkipSpace(end);
    return true;
}

bool ParseExecutableCommand(const wchar_t * command_line, wchar_t * executable, size_t capacity,
    const wchar_t *& arg_template)
{
    arg_template = nullptr;
    if (!command_line || !executable || !capacity)
    {
        return false;
    }

    const wchar_t * path = SkipSpace(command_line);
    const bool quoted = *path == L'"';
    if (quoted)
    {
        ++path;
    }
    const wchar_t * end = path;
    while (*end && *end != L'"' && (quoted || !IsSpace(*end)))
    {
        ++end;
    }
    if (quoted)
    {
        if (!*end || (end[1] && !IsSpace(end[1])))
        {
            return false;
        }
    }
    else if (*end == L'"')
    {
        return false;
    }

    CommandBuffer output(executable, capacity);
    if (!output.Append(path, end) || !IsAbsolutePath(executable))
    {
        return false;
    }

    arg_template = SkipSpace(quoted ? end + 1 : end);
    return true;
}

bool BuildCommandLine(const wchar_t * exe, const wchar_t * arg_template, const wchar_t * target,
    const wchar_t * args, wchar_t * output, size_t capacity)
{
    if (!exe || !*exe || !arg_template || !target || !*target || !args || !output || !capacity)
    {
        return false;
    }

    CommandBuffer command(output, capacity);
    if (!AppendQuoted(command, exe))
    {
        return false;
    }

    const wchar_t * separator = nullptr;
    const wchar_t * token = SkipSpace(arg_template);
    while (*token)
    {
        const wchar_t * end = ReadArgument(token, nullptr, true);
        if (!end)
        {
            return false;
        }

        const wchar_t * next = SkipSpace(end);
        const bool raw_tail = TokenEquals(token, end, L"%c");
        if (raw_tail && *next)
        {
            return false;
        }
        if (raw_tail && !*args)
        {
            return true;
        }
        if (!(separator ? command.Append(separator, token) : command.Append(L' ')))
        {
            return false;
        }

        if (raw_tail)
        {
            return command.Append(args);
        }
        if (!(TokenEquals(token, end, L"\"%m\"") ? AppendQuoted(command, target) : AppendLiteral(command, token, end)))
        {
            return false;
        }
        separator = end;
        token = next;
    }
    return true;
}

bool IsAbsolutePath(const wchar_t * path)
{
    if (!path)
    {
        return false;
    }
    if (const wchar_t * extended = SkipPrefix(path, L"\\\\?\\"))
    {
        if (const wchar_t * unc = SkipPrefix(extended, L"UNC\\"))
        {
            return IsUncPath(unc, false);
        }
        return IsDrivePath(extended, false) || IsVolumePath(extended);
    }
    if (IsPathSeparator(path[0], true) && IsPathSeparator(path[1], true))
    {
        return IsUncPath(path + 2, true);
    }
    return IsDrivePath(path, true);
}
