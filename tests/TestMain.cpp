#include "TestSupport.h"

#include <juce_events/juce_events.h>

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juce; // a message manager, for the Link socket tests
    return nctest::runAllTests(argc > 1 ? juce::String(argv[1]) : juce::String());
}
