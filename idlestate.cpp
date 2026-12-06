#include "idlestate.h"
#include "widget.h"
#include <QRandomGenerator>
#include <QActionGroup>
#include <QSignalBlocker>
#include "colorgrade.h"

IdleState::IdleState(QString name,QMovie *movie,Widget *widget,StateMachine *machine)
    : State(name,movie,widget,machine)
{
    menu=new QMenu(widget);
    menu->setObjectName("petMenu");
    auto action=[this](QMenu *parent,const QString &label,auto target) {
        auto *a=parent->addAction(label);
        connect(a,&QAction::triggered,this,[this,target]{
            this->widget->setHomeMode(false);
            cancelSequence();
            if (State *state=target()) this->widget->performState(state);
        });
        return a;
    };
    action1=action(menu,"向下看",[widget]{return widget->duckState;});
    action2=action(menu,"普通攻击",[widget]{return widget->attackState;});
    attackMenu=menu->addMenu("攻击变体");
    attackAltAction=action(attackMenu,"普通攻击（另一式）",[widget]{return widget->attackAltState;});
    attackUpAction=action(attackMenu,"向上攻击",[widget]{return widget->attackUpState;});
    attackDownAction=action(attackMenu,"下劈",[widget]{return widget->attackDownState;});
    attackDashAction=action(attackMenu,"冲刺攻击",[widget]{return widget->attackDashState;});
    attackChargedAction=action(attackMenu,"蓄力斩",[widget]{return widget->attackChargedState;});
    bindGroundAction=action(attackMenu,"缚丝（地面）",[widget]{return widget->bindGroundState;});
    bindAirAction=action(attackMenu,"缚丝（空中）",[widget]{return widget->bindAirState;});
    needleAction=attackMenu->addAction("针艺冲刺（野兽专属）");
    needleAction->setEnabled(false);
    connect(needleAction,&QAction::triggered,this,[this, widget]{
        widget->setHomeMode(false);
        cancelSequence();
        if (State *state = widget->specialState(2)) widget->performState(state);
    });
    needleThrowAction=action(attackMenu,"飞针牵引冲刺（通用动作）",[widget]{return widget->needleThrowState;});
    specialMenu=menu->addMenu("纹章专属动作");
    for (int i=0; i<3; ++i) {
        specialActions[i]=specialMenu->addAction("纹章动作");
        specialActions[i]->setEnabled(false);
        connect(specialActions[i],&QAction::triggered,this,[this,i]{
            this->widget->setHomeMode(false);
            cancelSequence();
            if (State *state=this->widget->specialState(i)) this->widget->performState(state);
        });
    }
    action3=action(menu,"冲刺",[widget]{return widget->dashState;});
    action4=action(menu,"格挡姿态",[widget]{return widget->parryState();});
    action5=action(menu,"跳跃",[widget]{return widget->jumpState;});
    action7=action(menu,"二段跳",[widget]{return widget->doubleJumpState;});
    auto *combo=menu->addAction("演示连招");
    connect(combo,&QAction::triggered,this,[this]{
        playSequence({this->widget->dashState,this->widget->attackState,
                      this->widget->attackAltState,this->widget->doubleJumpState});
    });
    crestMenu=menu->addMenu("纹章套装");
    const char *labels[CrestCount]={"猎手","漫游者","收割者","野兽","巫妪","建筑师","萨满"};
    crestGroup=new QActionGroup(this);
    for (int i=0;i<CrestCount;++i) {
        crestActions[i]=crestMenu->addAction(labels[i]);
        crestActions[i]->setCheckable(true);
        crestGroup->addAction(crestActions[i]);
        connect(crestActions[i],&QAction::triggered,this,[this,i]{this->widget->setCrestStyle(i);});
    }
    // Silksong renders Hornet through its hero shader and camera grade
    // (brighter, more saturated colours); each scene has its own values.
    auto *gradeMenu=menu->addMenu("游戏色彩（场景滤镜）");
    auto *gradeGroup=new QActionGroup(this);
    const auto gradeAction=[this,gradeMenu,gradeGroup](const QString &label,const QString &id){
        auto *a=gradeMenu->addAction(label);
        a->setCheckable(true);
        a->setData(id);
        gradeGroup->addAction(a);
        connect(a,&QAction::triggered,this,[this,id]{this->widget->setColorGrade(id);});
    };
    gradeAction("关闭（原始贴图颜色）",QStringLiteral("off"));
    gradeMenu->addSeparator();
    for (const auto &p:ColorGrade::instance().presets())
        gradeAction(p.id==ColorGrade::instance().defaultId()
                        ? QStringLiteral("%1（默认）").arg(p.label) : p.label, p.id);
    connect(gradeMenu,&QMenu::aboutToShow,this,[this,gradeGroup]{
        const QString id=this->widget->colorGrade();
        for (QAction *a:gradeGroup->actions())
            a->setChecked(a->data().toString()==(id.isEmpty()?QStringLiteral("off"):id));
    });
    subMenu=menu->addMenu("行动模式");
    modeGroup=new QActionGroup(this);
    const auto modeAction=[this](const QString &label,StateMachine::AutoMode mode){
        auto *a=subMenu->addAction(label);
        a->setCheckable(true);
        modeGroup->addAction(a);
        connect(a,&QAction::triggered,this,[this,mode]{this->widget->setHomeMode(false); stateMachine->setAutoMode(mode);});
        return a;
    };
    manualAction=modeAction("手动（停止自动行动）",StateMachine::ManualMode);
    quietAction=modeAction("安静陪伴（偶尔向下看，不移动）",StateMachine::QuietMode);
    wanderAction=modeAction("漫游（行走、偶尔跳跃）",StateMachine::WanderMode);
    activeAction=modeAction("活跃连招（移动与攻击组合）",StateMachine::ActiveMode);
    menu->addSeparator();
    controlAction=menu->addAction("键鼠控制（Esc 退出）");
    controlAction->setCheckable(true);
    controlAction->setChecked(widget->controlMode());
    connect(controlAction,&QAction::toggled,widget,&Widget::setControlMode);
    gamepadAction=menu->addAction("手柄控制（连接后启用）");
    gamepadAction->setCheckable(true);
    gamepadAction->setChecked(widget->gamepadEnabled());
    connect(gamepadAction,&QAction::toggled,widget,&Widget::setGamepadEnabled);
    keyBindingsAction=menu->addAction("修改键位绑定…");
    connect(keyBindingsAction,&QAction::triggered,widget,&Widget::showKeyBindingsDialog);
    challengeAction=menu->addAction("挑战（嘲讽，按当前纹章）");
    connect(challengeAction,&QAction::triggered,widget,&Widget::triggerChallenge);
    homeAction=menu->addAction("钟居：走回家休息");
    homeAction->setCheckable(true);
    homeAction->setChecked(widget->homeMode());
    // Hornet walks to the Bellhome door and goes in; checked while inside.
    connect(homeAction,&QAction::triggered,widget,[widget]{
        if (widget->homeMode()) widget->setHomeMode(false);
        else widget->goHome();
    });
    homeAnchorAction=menu->addAction("把钟居安放在当前位置并进入");
    connect(homeAnchorAction,&QAction::triggered,widget,&Widget::setHomeAnchorHere);
    climbAction=menu->addAction("在窗口边框上攀爬和站立");
    climbAction->setCheckable(true);
    climbAction->setChecked(widget->climbWindows());
    connect(climbAction,&QAction::toggled,widget,&Widget::setClimbWindows);
    topmostAction=menu->addAction("显示在其他窗口上方");
    topmostAction->setCheckable(true);
    topmostAction->setChecked(widget->alwaysOnTop());
    connect(topmostAction,&QAction::toggled,widget,&Widget::setAlwaysOnTop);
    action6=menu->addAction("退出");
    connect(action6,&QAction::triggered,qApp,&QApplication::quit);

    switchTimer=new QTimer(this);
    switchTimer->setObjectName("autoActionTimer");
    switchTimer->setSingleShot(true);
    connect(switchTimer,&QTimer::timeout,this,&IdleState::nextAction);
    connect(machine,&StateMachine::modeChanged,this,[this]{
        cancelSequence();
        // Switching mode always cancels the old movement/queue immediately.
        if (!this->widget->homeMode() && stateMachine->getCurrentState()!=this)
            stateMachine->changeState(this);
        updateModeActions();
        if (!this->widget->homeMode())
            schedule();
    });
    connect(widget,&Widget::mouseEvent,this,&IdleState::onMouseEvent);
    updateModeActions();
}
IdleState::~IdleState() { delete menu; }

void IdleState::cancelSequence()
{
    sequence.clear();
    switchTimer->stop();
}

void IdleState::schedule()
{
    switchTimer->stop();
    if (widget->mousePressed || menu->isVisible() || stateMachine->getCurrentState()!=this) return;
    if (!sequence.isEmpty()) {
        switchTimer->start(110); // Short settling pose between actions, not a full idle cycle.
        return;
    }
    const auto mode=stateMachine->autoMode();
    if (mode==StateMachine::ManualMode) return;
    int wait=mode==StateMachine::QuietMode ? 12000 :
             mode==StateMachine::WanderMode ? 5000 : 2800;
    switchTimer->start(wait+QRandomGenerator::global()->bounded(1800));
}

void IdleState::playSequence(const QList<State*> &states)
{
    widget->setHomeMode(false);
    cancelSequence();
    for (auto *state:states) if (state) sequence.enqueue(state);
    if (stateMachine->getCurrentState()!=this) stateMachine->changeState(this);
    schedule();
}

void IdleState::nextAction()
{
    if (widget->mousePressed || menu->isVisible() || stateMachine->getCurrentState()!=this) return;
    if (!sequence.isEmpty()) {
        widget->performState(sequence.dequeue());
        return;
    }
    const auto mode=stateMachine->autoMode();
    if (mode==StateMachine::ManualMode) return;
    if (mode==StateMachine::QuietMode) {
        stateMachine->changeState(widget->duckState);
        return;
    }
    const QRect screen=widget->screen()->availableGeometry();
    const int right=qMax(screen.left(),screen.right()-widget->width()+1);
    bool left=widget->facingLeft();
    if (widget->x()-screen.left()<140) left=false;
    else if (right-widget->x()<140) left=true;
    else if (QRandomGenerator::global()->bounded(100)<30) left=!left;
    widget->setFacingLeft(left);
    State *walk=left ? static_cast<State*>(widget->lwalkState) : static_cast<State*>(widget->rwalkState);
    int pattern=QRandomGenerator::global()->bounded(mode==StateMachine::ActiveMode ? 4 : 3);
    if (pattern==lastPattern) pattern=(pattern+1)%(mode==StateMachine::ActiveMode ? 4 : 3);
    lastPattern=pattern;
    QList<State*> actions;
    if (mode==StateMachine::WanderMode) {
        if (pattern==0) actions={walk};
        else if (pattern==1) actions={walk,widget->jumpState};
        else actions={widget->duckState,walk};
    } else {
        if (pattern==0) actions={walk,widget->attackState,widget->attackAltState};
        else if (pattern==1) actions={widget->jumpState,widget->attackState,widget->dashState};
        else if (pattern==2) actions={widget->dashState,widget->attackDashState,widget->attackState};
        else if (widget->attackChargedState)
            actions={widget->attackChargedState,widget->attackState,widget->doubleJumpState};
        else actions={widget->parryState(),widget->attackState,widget->doubleJumpState};
    }
    for (auto *state:actions) if (state) sequence.enqueue(state);
    if (!sequence.isEmpty()) widget->performState(sequence.dequeue());
    else schedule();
}

void IdleState::updateCrestActions()
{
    for(int i=0;i<CrestCount;++i) crestActions[i]->setChecked(i==widget->crestStyle());
    attackAltAction->setEnabled(widget->attackAltState!=nullptr);
    attackUpAction->setEnabled(widget->attackUpState!=nullptr);
    attackDownAction->setEnabled(widget->attackDownState!=nullptr);
    attackDashAction->setEnabled(widget->attackDashState!=nullptr);
    attackChargedAction->setEnabled(widget->attackChargedState!=nullptr);
    bindGroundAction->setEnabled(widget->bindGroundState!=nullptr);
    bindAirAction->setEnabled(widget->bindAirState!=nullptr);
    const bool needleAvailable = widget->crestStyle() == Widget::Beast &&
                                 widget->specialState(2) != nullptr;
    needleAction->setEnabled(needleAvailable);
    // These labels describe animation clips; they are not official skill names.
    // Keep developer clip identifiers such as "v3" out of the menu.
    static const char *labels[CrestCount][3] = {
        {"", "", ""},
        {"墙斩", "冲刺攻击（变体）", ""},
        {"冲刺上挑", "下劈（变体）", ""},
        {"旋转下劈", "旋转冲刺", "飞针冲刺"},
        {"反击斩", "下劈追击", "冲刺追击"},
        {"钻击", "蓄力钻击", ""},
        {"", "", ""},
    };
    for (int i=0; i<3; ++i) {
        const bool available=widget->specialState(i)!=nullptr;
        specialActions[i]->setText(available ? labels[widget->crestStyle()][i] : "（该纹章无此动作）");
        specialActions[i]->setEnabled(available);
    }
}
void IdleState::updateModeActions()
{
    const auto mode=stateMachine->autoMode();
    manualAction->setChecked(mode==StateMachine::ManualMode);
    quietAction->setChecked(mode==StateMachine::QuietMode);
    wanderAction->setChecked(mode==StateMachine::WanderMode);
    activeAction->setChecked(mode==StateMachine::ActiveMode);
    const QSignalBlocker controlBlocker(controlAction);
    const QSignalBlocker gamepadBlocker(gamepadAction);
    const QSignalBlocker homeBlocker(homeAction);
    const QSignalBlocker climbBlocker(climbAction);
    const QSignalBlocker topmostBlocker(topmostAction);
    climbAction->setChecked(widget->climbWindows());
    topmostAction->setChecked(widget->alwaysOnTop());
    homeAnchorAction->setEnabled(!widget->homeMode() && widget->motionCore() && widget->motionCore()->grounded());
    controlAction->setChecked(widget->controlMode());
    gamepadAction->setChecked(widget->gamepadEnabled());
    homeAction->setChecked(widget->homeMode());
    homeAction->setText(widget->homeMode() ? "离开钟居（恢复活动）"
                        : widget->homeTravelling() ? "钟居：正在走回家…" : "钟居：走回家休息");
}
void IdleState::enter()
{
    State::enter();
    schedule();
}
void IdleState::showMenu(const QPoint &position)
{
    const bool wasHome = widget->homeMode();
    State *homeStateBeforeMenu = stateMachine->getCurrentState();
    widget->clearHeldInput();
    cancelSequence();
    if (!wasHome)
        stateMachine->changeState(this);
    switchTimer->stop();
    updateCrestActions();
    updateModeActions();
    menu->exec(position);
    if (wasHome && widget->homeMode()) {
        // If the wake timer expired while the menu was open, preserve the
        // lying pose; otherwise restore the pose that was visible at entry.
        State *restore = stateMachine->getCurrentState() == widget->homeState
            ? widget->homeState
            : (stateMachine->getCurrentState() == widget->homeSitState
                   ? widget->homeSitState
                   : (homeStateBeforeMenu == widget->homeWakeState
                          ? widget->homeWakeState : widget->homeState));
        if (restore)
            stateMachine->changeState(restore);
    } else if (stateMachine->getCurrentState()==this) {
        schedule();
    }
}
void IdleState::onMouseEvent(QMouseEvent *event,QPoint mousePoint,int type)
{
    if (stateMachine->getCurrentState()!=this) return;
    if (type==State::MY_MOUSE_MOVE) {
        if (widget->x()>(event->globalPosition().toPoint()-mousePoint).x())
            stateMachine->changeState(widget->lwalkState);
        else stateMachine->changeState(widget->rwalkState);
    } else if (type==State::MY_MOUSE_RELEASE) schedule();
}
