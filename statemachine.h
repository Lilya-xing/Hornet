#ifndef STATEMACHINE_H
#define STATEMACHINE_H
#include"state.h"
class StateMachine : public QObject
{
    Q_OBJECT
public:
    enum AutoMode { ManualMode = 0, WanderMode, ActiveMode, QuietMode };
    explicit StateMachine(QObject *parent = nullptr);
    void changeState(State *newState);
    // Like changeState, but replays the clip when it is already current
    // (a second slash, a wall jump straight into another jump).
    void restartState(State *state);
    State*getCurrentState();
    bool getAutoSwitch();
    void setAutoSwitch(bool flag);
    void setAutoMode(AutoMode mode);
    AutoMode autoMode() const;
signals:
    void modeChanged();
protected:
    State *currentState;//当前状态
    bool autoSwitch;//自动切换
    AutoMode mode;
};

#endif // STATEMACHINE_H
