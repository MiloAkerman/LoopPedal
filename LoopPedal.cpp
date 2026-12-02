#include "daisy_seed.h"
#include <cstring>
#include "button_input.h" // 
#include "button_input.h" 
#include <cmath>

using namespace daisy;

DaisySeed hardware;

constexpr size_t SAMPLE_RATE = 48000;
constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 30;
constexpr size_t MAX_LAYERS = 4;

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
// button 2 initial state. Written by the main loop, read by the audio callback.
volatile AudioEffect currentEffect = AudioEffect::None;

// ---- Shoegaze (button 2): warm distortion into a long hall reverb -----------
// Written by the main loop, read by the audio callback.
volatile bool shoegazeOn = false;

// Warm distortion: gentle tanh soft clip.
constexpr float SG_DRIVE    = 5.0f;  // how hard the input is pushed into the clip
constexpr float SG_DIST_OUT = 0.6f;  // level of the distorted signal

// Hall reverb, Freeverb-style: 8 parallel damped comb filters build the tail,
// then 4 series all-pass filters smear it. Long delays + high feedback = hall.
constexpr float SG_REVERB_WET = 0.65f; // dry/wet mix while on: 0 = all dry, 1 = all reverb
constexpr float SG_FEEDBACK   = 0.95f; // decay length (~6.5 s); keep < 1
constexpr float SG_DAMP       = 0.35f; // high-frequency damping in the tail; higher = darker
constexpr float SG_IN_GAIN    = 0.015f;// input scaling into the comb bank

// Freeverb tunings at 48 kHz, stretched 1.5x for a larger room
constexpr size_t COMB_LENGTHS[8]    = {1823, 1939, 2085, 2214, 2322, 2435, 2543, 2640};
constexpr size_t ALLPASS_LENGTHS[4] = {908, 720, 557, 368};
constexpr size_t COMB_MAX    = 2640;
constexpr size_t ALLPASS_MAX = 908;

float combBuf[8][COMB_MAX] = {};
size_t combIdx[8] = {};
float combStore[8] = {};
float allpassBuf[4][ALLPASS_MAX] = {};
size_t allpassIdx[4] = {};

static float Shoegaze(float in)
{
    const bool on = shoegazeOn;

    // Warm distortion (only fed while the effect is on)
    float dist = on ? std::tanh(in * SG_DRIVE) * SG_DIST_OUT : 0.0f;

    // The reverb always runs, so the tail rings out after switching off
    float x = dist * SG_IN_GAIN;
    float wet = 0.0f;

    for(int c = 0; c < 8; c++)
    {
        float out = combBuf[c][combIdx[c]];
        combStore[c] = out * (1.0f - SG_DAMP) + combStore[c] * SG_DAMP;
        combBuf[c][combIdx[c]] = x + combStore[c] * SG_FEEDBACK;
        if(++combIdx[c] >= COMB_LENGTHS[c]) combIdx[c] = 0;
        wet += out;
    }

    for(int a = 0; a < 4; a++)
    {
        float buffered = allpassBuf[a][allpassIdx[a]];
        allpassBuf[a][allpassIdx[a]] = wet + buffered * 0.5f;
        wet = buffered - wet;
        if(++allpassIdx[a] >= ALLPASS_LENGTHS[a]) allpassIdx[a] = 0;
    }
    wet *= 3.0f * SG_REVERB_WET; // 3.0 = Freeverb's wet scale

    // Off: clean dry signal plus whatever tail is still decaying
    if(!on) return in + wet;
    return (1.0f - SG_REVERB_WET) * dist + wet;
}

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

// float DSY_SDRAM_BSS loopBuffer[MAX_SAMPLES];// buffer to hold the recorded loop, size defined in button_input.h
float DSY_SDRAM_BSS layers[MAX_LAYERS][MAX_SAMPLES];

size_t numLayers = 0;
size_t recordIndex = 0;
size_t playIndex = 0;
size_t loopLength = 0;

volatile int clearFrom = -1;

static float MixLayers(){
    //combines sound in all the layers
    float mix = 0.0f;
    for(size_t l = 0; l < numLayers; l++)
        mix += layers[l][playIndex];
    return mix;
}

static void PopLayer()
{
    if(numLayers > 0){
        numLayers--;
        clearFrom = (int)numLayers;
        //if there are layers, we set the last position layer to delete
    }
    if(numLayers == 0)
    {
        loopLength = 0;
        playIndex  = 0;
        loop_state = LoopState::Idle;
        //if there are no layers, reset length and playhead and move to idle state
    }
}
float ApplyEffect(float input){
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
    // Effect goes on the live input, so overdubs record what you hear
    input = Shoegaze(ApplyEffect(input));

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
            if(numLayers == 0){
                //if there are no layers currently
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
                    
                    //the number of layers becomes 1.

                    if(loopLength > 0){// only transition to playing if we have a valid loop
                        numLayers = 1;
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
                    layers[0][recordIndex] = input;
                    //the first layer recording becomes the input recording
                    recordIndex++;// increment the record index
                }
                if(recordIndex >= MAX_SAMPLES){// wrap around if we reach the end of the buffer
                    loopLength = recordIndex; 
                    playIndex = 0; 
                    numLayers = 1; 
                    loop_state = LoopState::Playing;
                }
            }
            // we are recording on top of stuff
            else {   // overdub: record a new layer on top, in time with the loop
                float out = input + MixLayers();
                if(held) {                       // discard overdub + pop top
                    clearFrom = (int)numLayers;
                    PopLayer();
                    if(numLayers > 0) loop_state = LoopState::Playing;
                }
                else if(pressed) {               // save overdub
                    numLayers++;
                    loop_state = LoopState::Playing;
                }
                else {
                    layers[numLayers][playIndex] = input;
                }
                if(loopLength > 0) playIndex = (playIndex + 1) % loopLength;
                return out;
            }
            return input;
        case LoopState::Playing:
        {
            float out = input + MixLayers();
            if(held)
                PopLayer();                              // remove top layer
            else if(pressed && numLayers < MAX_LAYERS)
                loop_state = LoopState::Recording;       // start overdub
            if(loopLength > 0) playIndex = (playIndex + 1) % loopLength;
            return out;
        }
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

    (void)held; // hold is unused for now

    // Each press toggles the shoegaze effect on/off; off is dry
    if(pressed){
        shoegazeOn = !shoegazeOn;
    }
}

int main(void)
{
    hardware.Configure();
    hardware.Init();
    InitButtons();   
    hardware.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);
    memset(layers, 0, sizeof(layers));
    // SDRAM isn't zeroed on boot; clear effect buffers so they don't play garbage
    memset(delayBuffer, 0, sizeof(delayBuffer));
    memset(vibratoBuffer, 0, sizeof(vibratoBuffer));
    hardware.StartAudio(AudioCallback);

    for(;;)
    {
        //popping all layers notified.
        int from = clearFrom;
        if(from >= 0){
            clearFrom = -1;
            for(size_t l = (size_t)from; l < MAX_LAYERS; l++)
                memset(layers[l], 0, sizeof(layers[l]));

        }
        HandleButton2();
        System::Delay(1);
    }
}
