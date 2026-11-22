#pragma once

#include <cstddef>
#include <vector>
#include "commands/command.h"
#include "common/GenerationParameters.h"

namespace commands::testing {

// Every GEN_PARAMS_SET payload sent, in order (cleared by reset()).
struct SentGenParams {
    uint8_t pattern;
    common::GenerationParameters params;
};
std::vector<SentGenParams>& sentGenParams();

std::vector<CommandMessage>& sentCommands();
void reset();
size_t countOf(Command cmd);

} // namespace commands::testing
