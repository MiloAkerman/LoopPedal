#include "daisy_seed.h"
#include <cstring>
#include "button_input.h" // 

using namespace daisy;

DaisySeed hardware;

constexpr size_t SAMPLE_RATE = 48000;
constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 30;
constexpr size_t MAX_LAYERS = 4;

enum class LoopState
{
    Idle,
    Recording,
    Playing,
};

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

int main(void)
{
    hardware.Configure();
    hardware.Init();
    InitButtons();   
    hardware.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);
    memset(layers, 0, sizeof(layers));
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
        // TODO: Poll/debounce buttons and publish events to the audio callback.
        System::Delay(1);
    }
}
