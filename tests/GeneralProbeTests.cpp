#include "GeneralProbe.h"

#include <iostream>
#include <string>

int main()
{
    using namespace BA2Limit::GeneralProbe;

    if (kResourcePath != "ba2limitsf/f258.txt" || kExpectedPayload.size() != 37 ||
        Fnv1a64(kExpectedPayload) != kExpectedFnv1a64 ||
        !MatchesExpectedPayload(kExpectedPayload) ||
        ShouldTriggerEarly(kEarlyTriggerArchiveIndex - 1) ||
        !ShouldTriggerEarly(kEarlyTriggerArchiveIndex) ||
        ShouldTriggerEarly(0xFFFF)) {
        std::cerr << "probe contract mismatch\n";
        return 1;
    }

    auto modified = std::string(kExpectedPayload);
    modified[0] ^= 1;
    if (MatchesExpectedPayload(modified)) {
        std::cerr << "modified payload was accepted\n";
        return 1;
    }
    if (MatchesExpectedPayload(kExpectedPayload.substr(0, kExpectedPayload.size() - 1))) {
        std::cerr << "truncated payload was accepted\n";
        return 1;
    }

    return 0;
}
