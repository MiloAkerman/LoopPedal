#include "daisy_seed.h"
#include "button_input.h" 
#include <cmath>

using namespace daisy;

DaisySeed hardware;

constexpr size_t SAMPLE_RATE = 48000;
constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 1;

// delay buffer: 0.25 seconds at 48 kHz
constexpr size_t DELAY_SAMPLES = 12000;
float DSY_SDRAM_BSS delayBuffer[DELAY_SAMPLES] = {};
size_t delayIndex = 0;
// vibrato buffer: 20 ms at 48 kHz
constexpr size_t VIBRATO_BUFFER_SIZE = 1024;
float DSY_SDRAM_BSS vibratoBuffer[VIBRATO_BUFFER_SIZE] = {};
size_t vibratoWriteIndex = 0;
float vibratoPhase = 0.0f;

enum class LoopState
{
    Idle,
    Recording,
    Playing,
};

// button 2 enum
enum class AudioEffect
{
    None,
    Overdrive,
    Delay,
    Vibrato
};
// button 2 initial state
AudioEffect currentEffect = AudioEffect::None;

// volume levels for button 2: 0 = 33%, 1 = 66%, 2 = 100%
int volumeIndex = 2;

const float volumeLevels[3] = {
    0.33f,
    0.66f,
    1.0f
};

// Dry/wet mix: 0 = dry, 1 = wet
float dryWet = 0.5f; // 0.5f represents a 50% mix of dry and wet signals, allowing for a balanced blend of the original and effected audio.

// Audio callback owns the state. Button events will drive transitions later.
LoopState loop_state = LoopState::Idle;

float DSY_SDRAM_BSS loopBuffer[MAX_SAMPLES];// buffer to hold the recorded loop, size defined in button_input.h

size_t recordIndex = 0;
size_t playIndex = 0;
size_t loopLength = 0;

float ApplyEffect(float input){//kelvin: mostlyy chat 'cause i dont know the technicalities of overdrivce
    switch(currentEffect){
        case AudioEffect::None:
            return input;
        case AudioEffect::Overdrive:
            {
                // Soft clipping distortion
                float wet = std::tanh(input * 3.0f);
                return (1.0f - dryWet) * input + dryWet * wet;
            }
        case AudioEffect::Delay:
            {
                float delayed = delayBuffer[delayIndex];
                // Feedback delay
                delayBuffer[delayIndex] = input + delayed * 0.35f;
                delayIndex = (delayIndex + 1) % DELAY_SAMPLES;
                return (1.0f - dryWet) * input + dryWet * delayed;
            }
        case AudioEffect::Vibrato:
            {
                constexpr float TWO_PI = 6.28318530718f;

                vibratoBuffer[vibratoWriteIndex] = input;

                // 5 Hz vibrato modulation
                float modulation = std::sin(vibratoPhase);

                // Variable delay: 5-10 ms
                float delaySamples =
                    360.0f + 120.0f * modulation;

                float readPosition =
                    static_cast<float>(vibratoWriteIndex)
                    - delaySamples;

                while(readPosition < 0.0f)
                    readPosition += VIBRATO_BUFFER_SIZE;

                size_t index0 =
                    static_cast<size_t>(readPosition);

                size_t index1 =
                    (index0 + 1) % VIBRATO_BUFFER_SIZE;

                float fraction =
                    readPosition - static_cast<float>(index0);

                // Linear interpolation
                float wet =
                    vibratoBuffer[index0] * (1.0f - fraction)
                    + vibratoBuffer[index1] * fraction;

                vibratoWriteIndex =
                    (vibratoWriteIndex + 1)
                    % VIBRATO_BUFFER_SIZE;

                vibratoPhase += TWO_PI * 5.0f / SAMPLE_RATE;

                if(vibratoPhase >= TWO_PI)
                    vibratoPhase -= TWO_PI;

                return (1.0f - dryWet) * input
                       + dryWet * wet;
            }
    }
    return input; // default case,bt it shoud not happen
}

float ProcessSample(float input)
{
    bool held = flag_held;
    bool pressed = flag_down;

    flag_held = false;
    flag_down = false;

    if(held){
        pressed = false; // ignore press if held
    }
    switch(loop_state)
    {
        case LoopState::Idle:
            // Monitor input while waiting for a recording request.
            if(pressed) // start recording on press, ignore held
            {
                recordIndex = 0;
                playIndex = 0;
                loopLength = 0;

                loop_state = LoopState::Recording;
            }
            return input;
        case LoopState::Recording:
            // TODO: Store input in the loop buffer and transition when finished.
            if(held){// discard current recording if held
                recordIndex = 0;
                playIndex = 0;
                loopLength = 0;
                loop_state = LoopState::Idle;

                return input;
            }
            else if(pressed){// finish recording on press and save 
                loopLength = recordIndex;// save the length of the loop
                playIndex = 0;// reset the play index for playback

                if(loopLength > 0){// only transition to playing if we have a valid loop
                    loop_state = LoopState::Playing;
                }
                else{
                    loop_state = LoopState::Idle; // stay in idle if no valid loop
                }
                
                return input;
            }
            // save samples to the loop buffer
            if(recordIndex < MAX_SAMPLES){// limit recording to 1 second (48000 samples at 48kHz)
                // TODO: Implement loop buffer storage
                loopBuffer[recordIndex] = input;
                recordIndex++;// increment the record index
            }
            if(recordIndex >= MAX_SAMPLES){// wrap around if we reach the end of the buffer
                looplength= recordIndex;// save the length of the loop
                recordIndex = 0;
                loop_state = LoopState::Playing; // transition to playing state
            }

            return input;
        case LoopState::Playing:
            // TODO: Read and wrap the recorded loop's playback position.
            if(held){
                recordIndex = 0;
                playIndex = 0;
                loopLength = 0;
                loop_state = LoopState::Idle;

                return input;
            }

            if(pressed){// stop playback on press and start new recording
                recordIndex = 0;
                playIndex = 0;
                loopLength = 0;
                loop_state = LoopState::Recording; // transition to recording state

                return input;
            }

            if(loopLength > 0)
            {
                float recordedSample = loopBuffer[playIndex];

                // apply volume to the recorded loop
                recordedSample *= volumeLevels[volumeIndex];

                // apply the selected effect
                recordedSample = ApplyEffect(recordedSample);

                // mix with live audio
                float output = input + recordedSample;

                playIndex++;

                if(playIndex >= loopLength)
                {
                    playIndex = 0;
                }

                // prevent clipping
                if(output > 1.0f)
                    output = 1.0f;
                else if(output < -1.0f)
                    output = -1.0f;

                return output;
            }

            return 0.0f;// shouldnt we return the input?
    }
    return 0.0f;
}

void AudioCallback(AudioHandle::InputBuffer  in,
                   AudioHandle::OutputBuffer out,
                   size_t                    size)
{
    // TODO: Consume button events here to update loop_state.
    for(size_t i = 0; i < size; ++i)
    {
        const float sample = ProcessSample(in[0][i]);
        out[0][i] = sample;
        out[1][i] = sample;
    }
}

// handle the button2 events for cycling through effects and adjusting volume
void HandleButton2(){
    bool pressed = flag_button2_down;
    bool held = flag_button2_held;

    flag_button2_down = false;
    flag_button2_held = false;

    if(held){// if the button is held, cycle through the effects
        // cycle through effects
        switch(currentEffect){
            case AudioEffect::None:
                currentEffect = AudioEffect::Overdrive;
                break;
            case AudioEffect::Overdrive:
                currentEffect = AudioEffect::Delay;
                break;
            case AudioEffect::Delay:
                currentEffect = AudioEffect::Vibrato;
                break;
            case AudioEffect::Vibrato:
                currentEffect = AudioEffect::None;
                break;
        }
    }
    else if(pressed){// if the button is pressed, cycle through the volume levels
        // cycle through volume levels
        volumeIndex = (volumeIndex + 1) % 3;
    }
}

int main(void)
{
    hardware.Configure();
    hardware.Init();
    hardware.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);
    hardware.StartAudio(AudioCallback);

    for(;;)
    {
        // TODO: Poll/debounce buttons and publish events to the audio callback.
        System::Delay(1);
    }
}
