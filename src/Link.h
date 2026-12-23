// Keeps KEY and SCALE the same on every Keystone that has LINK on.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

class LinkGroup : private juce::Timer
{
public:
    /** What is shared: key, scale, and the twelve notes of a custom scale. */
    using Shared = std::array<float, 14>;

    struct Member
    {
        virtual ~Member() = default;
        virtual bool isLinked() const = 0;
        virtual Shared readShared() const = 0;
        virtual void writeShared (const Shared&) = 0;
        bool joined = false;
    };

    void add (Member& m)
    {
        const juce::ScopedLock sl (lock);
        members.addIfNotAlreadyThere (&m);
        if (! isTimerRunning()) startTimerHz (15);
    }

    void remove (Member& m)
    {
        const juce::ScopedLock sl (lock);
        members.removeFirstMatchingValue (&m);
        if (members.isEmpty()) stopTimer();
    }

    /** One round: whoever changed since the last round is copied to the others.  A newcomer takes
        over what the group already has. */
    void sync()
    {
        const juce::ScopedLock sl (lock);
        bool anyone = false;
        for (auto* m : members)
        {
            if (! m->isLinked()) m->joined = false;
            anyone = anyone || m->joined;
        }
        for (auto* m : members)
            if (m->joined && m->readShared() != current)
            {
                current = m->readShared();
                break;
            }
        for (auto* m : members)
        {
            if (! m->isLinked()) continue;
            if (! anyone) { current = m->readShared(); anyone = true; }     // first one in sets the tone
            m->joined = true;
            if (m->readShared() != current) m->writeShared (current);
        }
    }

private:
    void timerCallback() override { sync(); }

    juce::CriticalSection lock;
    juce::Array<Member*> members;
    Shared current {};
};
