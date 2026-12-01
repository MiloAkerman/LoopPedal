#include "daisy_seed.h"
#include "button_input.h"
using namespace daisy;

//only button 1 is used for 'press' and 'held'
static GPIO button1;
static GPIO button2;
static TimerHandle buttonTimer;                          // NEW

volatile bool flag_down = false;
volatile bool flag_held = false;
const uint32_t t_hold = 1000;


//pressin button 2 cycles between 3 volume levels: 33%, 66%, 100%
volatile bool flag_button2_down = false;
volatile bool flag_button2_held = false;

static bool button2IsDown = false;
static bool button2HeldReported = false;
static uint32_t button2DownStart = 0;

static bool heldReported = false;
static uint32_t downStart = 0;
static bool isDown = false;

// --- your functions: unchanged ---
bool Button1Pressed(){
    if (button1.Read()){
        isDown = false;
        return false;
    }
    else{
        if (!isDown){
            downStart = System::GetNow();
            flag_down = true;
        }
        isDown = true;
        return true;
    }
}


bool Button1Held(){
    if (isDown && !heldReported && (System::GetNow() - downStart >= t_hold)){
        flag_held    = true;
        heldReported = true;
        return true;
    }
    if (!isDown) heldReported = false;
    return false;
}

// --- the ISR: hardware calls this every 1 ms ---      // NEW
static void ButtonISR(void* data)                        // NEW
{                                                        // NEW
    Button1Pressed();                                    // NEW
    Button1Held();                                       // NEW
    Button2Pressed();                                    // NEW
    Button2Held();                                       // NEW
}                                                        // NEW

void InitButtons()
{
    button1.Init(seed::D0, GPIO::Mode::INPUT, GPIO::Pull::PULLUP);   // was D3
    button2.Init(seed::D1, GPIO::Mode::INPUT, GPIO::Pull::PULLUP);   // was D4
    TimerHandle::Config cfg;                             // NEW
    cfg.periph     = TimerHandle::Config::Peripheral::TIM_5;  // NEW
    cfg.enable_irq = true;                               // NEW
    cfg.period     = System::GetPClk2Freq() / 100;      // NEW: 10 ms
    buttonTimer.Init(cfg);                               // NEW
    buttonTimer.SetCallback(ButtonISR);                  // NEW
    buttonTimer.Start();                                 // NEW
}

bool Button2Pressed(){
    bool currentlyDown = !button2.Read();// button is active low

    if(currentlyDown && !button2IsDown)// if button is down and was not down before, it is a new press
    {
        // Button 2 just pressed
        button2DownStart = System::GetNow();// record the time of the press
        button2IsDown = true;// mark the button as down
        button2HeldReported = false;// mark that the held event has not been reported yet
    }

    else if(!currentlyDown && button2IsDown)// if button is not down and was down before, it is a release
    {
        // Button 2 just released
        button2IsDown = false;

        if(!button2HeldReported)// if the held event has not been reported yet, it is a press
        {
            flag_button2_down = true;// mark the button as pressed
        }
        
        button2HeldReported = false;// reset the held event reported flag
    }

    return currentlyDown;// return the current state of the button
}

bool Button2Held(){
    if(button2IsDown && !button2HeldReported && (System::GetNow() - button2DownStart >= t_hold))// if button is down, held event has not been reported, and the time since the press is greater than or equal to the hold time
    {
        flag_button2_held = true;// mark the button as held
        button2HeldReported = true;// mark that the held event has been reported
        return true;// return true
    }

    return false;// return false
}