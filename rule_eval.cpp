#include <rule_eval.h>

namespace
{
constexpr unsigned MaxNesting = 64;

enum class Operation
{
    None,
    Or,
    And,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    Add,
    Subtract
};

struct OperatorToken
{
    Operation operation;
    unsigned precedence;
    unsigned length;
};

OperatorToken ReadOperator(const wchar_t * text)
{
    switch (*text)
    {
    case L'|':
        if (text[1] == L'|')
        {
            return {Operation::Or, 1, 2};
        }
        break;
    case L'&':
        if (text[1] == L'&')
        {
            return {Operation::And, 2, 2};
        }
        break;
    case L'=':
        if (text[1] == L'=')
        {
            return {Operation::Equal, 3, 2};
        }
        break;
    case L'!':
        if (text[1] == L'=')
        {
            return {Operation::NotEqual, 3, 2};
        }
        break;
    case L'<':
        return text[1] == L'=' ? OperatorToken{Operation::LessEqual, 4, 2} : OperatorToken{Operation::Less, 4, 1};
    case L'>':
        return text[1] == L'=' ? OperatorToken{Operation::GreaterEqual, 4, 2}
                              : OperatorToken{Operation::Greater, 4, 1};
    case L'+':
        if (text[1] != L'+')
        {
            return {Operation::Add, 5, 1};
        }
        break;
    case L'-':
        return {Operation::Subtract, 5, 1};
    }
    return {Operation::None, 0, 0};
}

bool ApplyOperator(Operation operation, uint64_t & left, uint64_t right)
{
    switch (operation)
    {
    case Operation::Or:
        left = left || right;
        return true;
    case Operation::And:
        left = left && right;
        return true;
    case Operation::Equal:
        left = left == right;
        return true;
    case Operation::NotEqual:
        left = left != right;
        return true;
    case Operation::Less:
        left = left < right;
        return true;
    case Operation::LessEqual:
        left = left <= right;
        return true;
    case Operation::Greater:
        left = left > right;
        return true;
    case Operation::GreaterEqual:
        left = left >= right;
        return true;
    case Operation::Add:
        if (right > UINT64_MAX - left)
        {
            return false;
        }
        left += right;
        return true;
    case Operation::Subtract:
        if (right > left)
        {
            return false;
        }
        left -= right;
        return true;
    case Operation::None:
        return false;
    }
    return false;
}

unsigned ReadDigit(wchar_t character)
{
    if (character >= L'0' && character <= L'9')
    {
        return static_cast<unsigned>(character - L'0');
    }
    if (character >= L'a' && character <= L'f')
    {
        return static_cast<unsigned>(character - L'a' + 10);
    }
    if (character >= L'A' && character <= L'F')
    {
        return static_cast<unsigned>(character - L'A' + 10);
    }
    return 16;
}

class RuleParser
{
public:
    RuleParser(const wchar_t * expression, const uint8_t * data, size_t size)
        : cursor(expression), bytes(data), byte_count(size)
    {
    }

    RuleResult Evaluate()
    {
        uint64_t value = 0;
        if (!ParseExpression(1, 0, true, value) || *cursor != L'\0')
        {
            return RuleResult::Invalid;
        }
        return value ? RuleResult::Match : RuleResult::NoMatch;
    }

private:
    void SkipWhitespace()
    {
        while (*cursor == L' ' || (*cursor >= L'\t' && *cursor <= L'\r'))
        {
            ++cursor;
        }
    }

    bool Consume(const wchar_t * token)
    {
        const wchar_t * end = cursor;
        while (*token)
        {
            if (*end++ != *token++)
            {
                return false;
            }
        }
        cursor = end;
        return true;
    }

    bool ParseExpression(unsigned min_precedence, unsigned nesting, bool evaluate, uint64_t & value)
    {
        if (!ParsePrimary(nesting, evaluate, value))
        {
            return false;
        }

        for (;;)
        {
            SkipWhitespace();
            const OperatorToken token = ReadOperator(cursor);
            if (token.precedence < min_precedence)
            {
                return true;
            }

            cursor += token.length;
            // Skipped operands still have to parse, but cannot read bytes or fail arithmetic.
            const bool short_circuit = (token.operation == Operation::Or && value != 0) ||
                (token.operation == Operation::And && value == 0);
            uint64_t right = 0;
            if (!ParseExpression(token.precedence + 1, nesting, evaluate && !short_circuit, right) ||
                (evaluate && !ApplyOperator(token.operation, value, right)))
            {
                return false;
            }
        }
    }

    bool ParsePrimary(unsigned nesting, bool evaluate, uint64_t & value)
    {
        SkipWhitespace();
        while (*cursor == L'+' && cursor[1] != L'+')
        {
            ++cursor;
            SkipWhitespace();
        }

        if (*cursor == L'(')
        {
            return ParseDelimited(L'(', L')', nesting, evaluate, value);
        }
        if (*cursor >= L'0' && *cursor <= L'9')
        {
            return ParseLiteral(evaluate, value);
        }
        if (Consume(L"size"))
        {
            value = byte_count;
            return true;
        }
        if (Consume(L"byte"))
        {
            return ParseRead(1, nesting, evaluate, value);
        }
        if (Consume(L"word"))
        {
            return ParseRead(2, nesting, evaluate, value);
        }
        if (Consume(L"dword"))
        {
            return ParseRead(4, nesting, evaluate, value);
        }
        if (Consume(L"qword"))
        {
            return ParseRead(8, nesting, evaluate, value);
        }
        return false;
    }

    bool ParseDelimited(wchar_t open, wchar_t close, unsigned nesting, bool evaluate, uint64_t & value)
    {
        SkipWhitespace();
        if (*cursor != open || nesting == MaxNesting)
        {
            return false;
        }
        ++cursor;
        if (!ParseExpression(1, nesting + 1, evaluate, value) || *cursor != close)
        {
            return false;
        }
        ++cursor;
        return true;
    }

    bool ParseLiteral(bool evaluate, uint64_t & value)
    {
        const bool hex = cursor[0] == L'0' && (cursor[1] == L'x' || cursor[1] == L'X');
        if (hex)
        {
            cursor += 2;
        }
        const unsigned base = hex ? 16 : 10;
        const uint64_t last_safe_value = hex ? UINT64_MAX / 16 : UINT64_MAX / 10;
        const unsigned last_safe_digit = hex ? UINT64_MAX % 16 : UINT64_MAX % 10;
        unsigned digit = ReadDigit(*cursor);
        if (digit >= base)
        {
            return false;
        }

        value = 0;
        do
        {
            if (evaluate)
            {
                if (value > last_safe_value || (value == last_safe_value && digit > last_safe_digit))
                {
                    return false;
                }
                value = (hex ? value << 4 : value * 10) + digit;
            }
            digit = ReadDigit(*++cursor);
        } while (digit < base);
        return true;
    }

    bool ParseRead(size_t width, unsigned nesting, bool evaluate, uint64_t & value)
    {
        uint64_t offset = 0;
        if (!ParseDelimited(L'[', L']', nesting, evaluate, offset))
        {
            return false;
        }
        if (!evaluate)
        {
            return true;
        }
        if (!bytes || offset > byte_count || width > byte_count - static_cast<size_t>(offset))
        {
            return false;
        }

        const uint8_t * start = bytes + static_cast<size_t>(offset);
        value = 0;
        for (size_t i = width; i > 0; --i)
        {
            value = (value << 8) | start[i - 1];
        }
        return true;
    }

    const wchar_t * cursor;
    const uint8_t * bytes;
    size_t byte_count;
};
} // namespace

RuleResult EvaluateProbeRule(const wchar_t * expression, const uint8_t * data, size_t size)
{
    return expression ? RuleParser(expression, data, size).Evaluate() : RuleResult::Invalid;
}
