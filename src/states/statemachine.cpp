#include "statemachine.h"

StateMachine::StateMachine(QObject *parent)
    :QObject(parent)
{
    currentState=nullptr;
    autoSwitch=false;
    mode=ManualMode;
}

void StateMachine::changeState(State *newState)
{
    if (!newState || currentState == newState)
        return;
    if (currentState && currentState != newState)
        currentState->exit();
    currentState=newState;
    currentState->enter();
}

State *StateMachine::getCurrentState()
{
    return currentState;
}

bool StateMachine::getAutoSwitch()
{
    return autoSwitch;
}

void StateMachine::setAutoSwitch(bool flag)
{
    setAutoMode(flag ? WanderMode : ManualMode);
}

void StateMachine::setAutoMode(AutoMode value)
{
    if (value < ManualMode || value > QuietMode) return;
    mode=value;
    autoSwitch=(value==WanderMode || value==ActiveMode);
    emit modeChanged();
}

StateMachine::AutoMode StateMachine::autoMode() const
{
    return mode;
}

void StateMachine::restartState(State *state)
{
    if (!state)
        return;
    if (currentState == state) {
        currentState->exit();
        currentState->enter();
        return;
    }
    changeState(state);
}
