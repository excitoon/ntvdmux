#pragma once
#include <stdint.h>
#include <stddef.h>

enum class RuleResult
{
    NoMatch,
    Match,
    Invalid
};

RuleResult EvaluateProbeRule(const wchar_t * expression, const uint8_t * data, size_t size);
