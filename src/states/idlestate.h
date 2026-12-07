#ifndef IDLESTATE_H
#define IDLESTATE_H

#include "state.h"
#include <QQueue>

class IdleState:public State{
    Q_OBJECT
public:
    static constexpr int CrestCount = 7;
    IdleState(QString name,QMovie *movie,Widget *widget,StateMachine *stateMachine);
    virtual ~IdleState();
    void enter()override;
    void updateCrestActions();
    void updateModeActions();
    void showMenu(const QPoint &position);
    void cancelSequence();
    int pendingActions() const { return sequence.size(); }
    void playSequence(const QList<State*> &states);
    void schedule();
protected slots:
    void onMouseEvent(QMouseEvent*event,QPoint mousePoint,int eventType)override;
protected:
    QMenu *menu;
    QMenu *subMenu;
    QMenu *attackMenu;
    QMenu *specialMenu;
    QMenu *crestMenu;
    QAction* selectedAction;
    QAction *action1;
    QAction *action2;
    QAction *action3;
    QAction *action4;
    QAction *action5;
    QAction *action6;
    QAction *action7;
    QAction *attackAltAction;
    QAction *attackUpAction;
    QAction *attackDownAction;
    QAction *attackDashAction;
    QAction *attackChargedAction;
    QAction *bindGroundAction;
    QAction *bindAirAction;
    QAction *needleAction;
    QAction *needleThrowAction;
    QAction *specialActions[3]{};
    QAction *crestActions[CrestCount]{};
    QActionGroup *crestGroup;
    QAction *topmostAction;
    QAction *manualAction;
    QAction *wanderAction;
    QAction *activeAction;
    QAction *quietAction;
    QActionGroup *modeGroup;
    QAction *controlAction;
    QAction *gamepadAction;
    QAction *homeAction;
    QAction *keyBindingsAction;
    QAction *challengeAction;
    QAction *homeAnchorAction;
    QAction *climbAction;
private:
    QQueue<State*> sequence;
    int lastPattern = -1;
    void nextAction();
};

#endif // IDLESTATE_H
