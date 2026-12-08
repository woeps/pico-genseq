#pragma once

#include <vector>
#include <cstdint>
#include "PlayingOrder.h"

namespace common {

    enum Flank : uint8_t {
        LOW = 0,
        RISING = 1,
        HIGH = 2,
        FALLING = 3
    };

    // Class to represent a gate pattern (on/off values for each tick)
    class GateSet {
    public:
        GateSet(const std::vector<bool>& gates = {});
        const std::vector<bool>& getGates() const;
        void setGates(const std::vector<bool>& gates);
        
        // Get the total length of the pattern in ticks
        uint32_t getLength() const;

        void setPosition(uint32_t position);
        uint32_t getPosition() const;
        // The step that was current before the last advance (the step serviced at the latest tick).
        uint32_t getPreviousPosition() const { return previousPosition; }
        
        // Check if a gate is active at the given tick position
        Flank getFlank() const;

        bool getGate() const;

        void reset();

        // Playing order of the programmed steps (blocks of stepLength ticks).
        // FORWARDS plays tick by tick as always; BACKWARDS and PENDULUM move
        // between blocks at block boundaries only. RANDOM is not supported for
        // gates and plays forwards. A change takes effect at the next block end.
        void setOrder(PlayingOrder order);
        PlayingOrder getOrder() const;
        void setStepLength(uint8_t stepLength);
        uint8_t getStepLength() const;

        // Move to the next tick according to the order (replaces the inline
        // (position + 1) % size of the sequencer).
        void advance();

        // Take over the playback phase of the gate set this one replaces while
        // playing: keep the position (wrapped to the new length) and derive the
        // pending flank from the gate that actually sounded last, so a mid-play
        // edit neither restarts at step 0 nor fires a spurious onset. A replaced
        // set still in its fresh reset() state keeps the normal start flank.
        void continueFrom(const GateSet& previous);

        /// Create a gate set based on the Euclidean algorithm (Bjorklund's algorithm)
        ///
        /// \param steps The total number of steps in the pattern
        /// \param pulses The number of pulses to distribute evenly
        /// \param rotation The rotation in steps to apply to the resulting pattern
        /// \param stepLength The length of each step in ticks
        /// \param gateLength The gate length as a percentage of the interval until the next pulse
        ///
        /// \return A GateSet with the generated pattern
        static GateSet createEuclidean(uint8_t steps, uint8_t pulses, uint8_t rotation,
                                       uint8_t stepLength, uint8_t gateLength);

    private:
        std::vector<bool> gates;
        uint32_t position;
        uint32_t previousPosition;
        Flank flank;
        PlayingOrder order_ = PlayingOrder::FORWARDS;
        uint8_t stepLength_ = 0;
        int8_t stepDirection_ = 1;
    };
} // namespace common
