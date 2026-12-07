#ifndef STATE_H
#define STATE_H
#include <QWidget>
#include <QMap>
#include <QMovie>
#include <QString>
#include <QTimer>
#include<QMouseEvent>
#include"QPropertyAnimation"
#include <QElapsedTimer>
#include <QVector>
class Widget;
class StateMachine;
/* 状态基类 */
class State:public QObject{

    Q_OBJECT
protected:
    QString name;
    QMovie *movie;//该state对应的动画
    Widget *widget;
    StateMachine *stateMachine;
    /* 位移动画 */
    QPropertyAnimation *animation;
    QTimer *delayTimer;
    /*状态机转移时间*/
    QTimer *switchTimer ;
    // Wall-clock playback for one-shot clips: the frame shown is chosen from
    // the time since the clip started (cumulative frame delays), so a clip
    // lasts exactly its authored length no matter how many frames it has or
    // how late a timer fires.  QMovie's own timer restarts after every frame
    // and drifts by a little each frame.  At the end clockFinished() runs.
    void startClockPlayback();
    void stopClockPlayback();
    virtual void clockFinished();
private:
    void clockTick();
    QVector<int> clockFrameEnds;
    QString clockFile;
    QTimer *clockTicker = nullptr;
    QElapsedTimer clockElapsed;
public:
    State(QString name,QMovie *movie,Widget *widget,StateMachine *stateMachine);
    virtual ~State();
    QString getName();
    QMovie *getMovie();
    virtual void enter();
    virtual void exit();
    // Wall climbing and the ledge pull-up face the wall instead of away.
    virtual bool facesWall() const { return false; }
    virtual void update();
    enum{
        MY_MOUSE_MOVE,
        MY_MOUSE_PRESS,
        MY_MOUSE_RELEASE,
        MY_MOUSE_ENTER,
        MY_MOUSE_EXIT
    };
signals:
    void enterState(State*);
    void changeState(QString state);
    void movieFinished(State *);

public slots:

    //处理鼠标事件(鼠标事件，鼠标位置，窗口位置，事件类型)
    virtual void onMouseEvent(QMouseEvent*event,QPoint mousePosition,int eventType);
};


#endif // STATE_H
