#include "widget.h"
#include "colorgrade.h"
#include <QEventLoop>
#include <QDebug>
#include <QFile>
#include <QSettings>
#include <QElapsedTimer>
#include <QScreen>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>
static void waitMs(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }
static void check(bool ok, const char *what) { if (!ok) qFatal("FAIL: %s", what); qInfo("PASS: %s", what); }
int main(int argc,char**argv) {
 QApplication app(argc,argv); app.setQuitOnLastWindowClosed(false);
 QCoreApplication::setOrganizationName("HornetSmoke"); QCoreApplication::setApplicationName("HornetSmoke"); QSettings().remove("Graphics/colorGrade");
 // Exercise release on visible top/side edges and falling from open space.
 PlatformWorld world;
 world.setFakeWindows({{42, QRectF(200, 200, 400, 300)}});
 world.refresh();
 HeroMotion top(&world); top.setFeet({400, 250}); top.drop(true);
 {
  // HeroController jump: JUMP_SPEED held for JUMP_STEPS fixed steps, then
  // Physics2D gravity (60 u/s^2): apex ~5.48 units = ~351 px at 64 px/unit.
  PlatformWorld low; low.setFakeWindows({{7, QRectF(100, 560, 600, 30)}}); low.refresh();
  HeroMotion j(&low); j.setFeet({400,560}); j.drop(true);
  HeroMotion::Input in; in.jump=true; j.setInput(in);
  check(j.pressJump()==HeroMotion::GroundJump,"ground jump starts");
  double minY=560;
  for (int i=0;i<120 && !(i>10 && j.grounded());++i) { j.step(1.0/60); minY=std::min(minY,j.feet().y()); }
  qInfo()<<"Full jump apex px"<<560-minY;
  check(std::abs((560-minY)-351)<8,"full jump height matches the game");
  HeroMotion t(&low); t.setFeet({400,560}); t.drop(true);
  HeroMotion::Input tap; tap.jump=true; t.setInput(tap); t.pressJump();
  t.step(0.02); tap.jump=false; t.setInput(tap);
  minY=560;
  for (int i=0;i<120 && !(i>10 && t.grounded());++i) { t.step(1.0/60); minY=std::min(minY,t.feet().y()); }
  qInfo()<<"Tap jump apex px"<<560-minY;
  check(560-minY < 120,"released jump is cut short");
 }
 check(top.grounded() && top.groundWindowId()==42 && std::abs(top.feet().y()-200)<0.1,
       "drop near window top lands on it");
 HeroMotion left(&world); left.setFeet({180, 350}); left.drop(true);
 check(left.wallSide()==1, "drop near left window border grabs it");
 HeroMotion right(&world); right.setFeet({620, 350}); right.drop(true);
 check(right.wallSide()==-1, "drop near right window border grabs it");
 HeroMotion fall(&world); fall.setFeet({400, 90}); fall.drop(true);
 check(fall.inAir(), "release well above a window does not teleport");
 for (int i=0;i<100 && !fall.grounded();++i) fall.step(.01);
 check(fall.grounded() && fall.groundWindowId()==42, "fall lands on the nearest window top");
 HeroMotion interior(&world); interior.setFeet({400, 450}); interior.drop(true);
 check(interior.inAir(), "release away from borders does not snap to a window");
 world.setFakeWindows({{77, QRectF(100, -100, 600, 400)}, {42, QRectF(200, 200, 400, 300)}});
 world.refresh();
 HeroMotion hidden(&world); hidden.setFeet({400, 220}); hidden.drop(true);
 check(hidden.inAir(), "hidden window top does not attract a release");
 // A high window must be reachable even when its top is close to the menu bar.
 const QRectF area = QGuiApplication::primaryScreen()->availableGeometry();
 const double highTop = area.top() + 150;
 world.setFakeWindows({{88, QRectF(area.left()+200, highTop, 300, 240)}});
 world.refresh();
 HeroMotion high(&world); high.setFeet({area.left()+300, highTop+180}); high.drop();
 high.startScript(0, -220, .2, 0, false);
 for (int i=0;i<20;++i) high.step(.01);
 check(high.feet().y() < highTop, "upward movement reaches above a high window top");
 for (int i=0;i<100 && !high.grounded();++i) high.step(.01);
 check(high.grounded() && high.groundWindowId()==88, "land on high window near screen top");
 // A mouse holding Hornet by her head cannot move the cursor above the
 // physical screen. The feet may therefore still be far below a high ledge.
 world.setFakeWindows({{99, QRectF(area.left(), area.top(), area.width(), area.height())}});
 world.refresh();
 HeroMotion topDrag(&world); topDrag.setFeet({area.left()+300, area.top()+170}); topDrag.drop(true);
 check(topDrag.feet().y() >= area.top()+120 && !topDrag.grounded(),
       "release near screen top keeps the pet visible");
 HeroMotion climbMax(&world); climbMax.setFeet({area.left()+29, area.top()+330}); climbMax.drop();
 HeroMotion::Input climbMaxInput; climbMaxInput.left=true; climbMaxInput.up=true; climbMax.setInput(climbMaxInput);
 for (int i=0;i<300 && !climbMax.atScreenWallTop();++i) climbMax.step(.01);
 check(climbMax.wallSide()==-1 && climbMax.feet().y() >= area.top()+120 && climbMax.atScreenWallTop(),
       "climbing at screen top remains visible");
 world.setUseWindows(false); world.refresh();
 HeroMotion edge(&world); edge.setFeet({area.left()+29, area.top()+330}); edge.drop();
 HeroMotion::Input climb; climb.left = true; climb.up = true; edge.setInput(climb);
 for (int i=0;i<250 && !edge.atScreenWallTop();++i) edge.step(.01);
 check(edge.wallSide()==-1 && edge.atScreenWallTop(), "screen wall climb reaches top edge");
 Widget w; w.show(); w.setControlMode(true); w.setClimbWindows(false);
 w.setAlwaysOnTop(true);
 check(w.alwaysOnTop() && w.windowFlags().testFlag(Qt::WindowStaysOnTopHint),
       "topmost setting enabled");
 w.setControlMode(false); w.setControlMode(true);
 check(w.alwaysOnTop() && w.windowFlags().testFlag(Qt::WindowStaysOnTopHint),
       "topmost survives control mode changes");
 // A tall transparent canvas must shrink above the viewport without moving
 // Hornet's feet; otherwise macOS clamps the invisible window top.
 w.motionCore()->setFeet({area.center().x(), area.top()+100.0});
 w.motionCore()->drop(); waitMs(60);
 check(w.height()<560 && std::abs((w.y()+379-(560-w.height()))-w.motionCore()->feet().y())<4,
       "top crop preserves the physical foot position");
 w.motionCore()->setFeet({area.center().x(), area.top()+550.0});
 w.motionCore()->drop(); waitMs(60);
 check(w.height()==560, "sprite canvas restores after leaving the screen top");
 for (bool left : {false,true}) {
  w.stateMachine->changeState(w.idleState); w.motionCore()->setFeet(QPointF(left?area.right()-100:area.left()+100,area.top()+area.height())); w.motionCore()->drop(); waitMs(80);
  qInfo()<<"area"<<area<<w.motionCore()->feet();
  check(w.motionCore()->grounded(),"harpoon test starts on the floor");
  w.setFacingLeft(left); w.motionCore()->setFacingLeft(left); w.performState(w.needleThrowState);
  double x=w.motionCore()->feet().x(), y=w.motionCore()->feet().y(); waitMs(220);
  check(std::abs(w.motionCore()->feet().x()-x)<1,"needle leaves before Hornet moves");
  qInfo()<<"lift"<<(y-w.motionCore()->feet().y());
  check(std::abs((y-w.motionCore()->feet().y())-16)<1,"Kick Up? lifts Hornet 0.25 u, gravity off");
  qInfo()<<"Frame at 220ms:"<<w.needleThrowState->getMovie()->currentFrameNumber();
  check(w.needleThrowState->getMovie()->currentFrameNumber()>3,"projectile frames advance during stationary body phase");
  waitMs(600);
  double distance=(w.motionCore()->feet().x()-x)*(left?-1:1);
  qInfo()<<"Harpoon distance"<<distance;
  // Dash 70 u/s x 0.1 s = 448 px, Catch DecelerateV2 0.75 adds ~205 px,
  // then the short drop with HarpoonDashEnd's decaying carry.
  check(distance>640 && distance<760,"Hornet dashes to the needle and slides through the catch");
  waitMs(500); check(w.stateMachine->getCurrentState()!=w.needleThrowState,"needle action finishes");
 }
 for (int crest=0;crest<7;++crest) { w.setCrestStyle(crest); w.triggerChallenge(); waitMs(30); }
 {
  // Ground parry and bind: rooted, gravity-free FSM programs.
  w.stateMachine->changeState(w.idleState); w.motionCore()->setFeet(QPointF(area.center().x(),area.top()+area.height())); w.motionCore()->drop(); waitMs(60);
  w.performState(w.parryState());
  check(w.stateMachine->getCurrentState()==w.defenceGroundState,"ground parry uses Parry Stance Ground");
  waitMs(300); check(w.motionCore()->programRunning(),"parry holds control through stance");
  waitMs(500); check(w.stateMachine->getCurrentState()!=w.defenceGroundState,"parry finishes");
  for (int crest=0;crest<7;++crest) {
   w.setCrestStyle(crest); w.stateMachine->changeState(w.idleState); waitMs(40);
   check(w.bindGroundState && w.bindAirState,"every crest can bind");
   double y0=w.motionCore()->feet().y();
   w.performState(w.bindGroundState); waitMs(150);
   check(w.motionCore()->programRunning(),"bind runs its Spell Control program");
   qInfo()<<"bind crest"<<crest<<"rise"<<(y0-w.motionCore()->feet().y());
   { QElapsedTimer bt; bt.start(); while (w.stateMachine->getCurrentState()==w.bindGroundState && bt.elapsed()<4000) waitMs(10);
     qInfo()<<"bind state lasted"<<bt.elapsed()+150<<"ms"; }
   check(w.stateMachine->getCurrentState()!=w.bindGroundState,"bind finishes");
   waitMs(400);
  }
 }
 {
  // Mantle FSM ledge grab: jumping toward a window whose top is just above
  // her feet catches the corner and pulls her up onto it.
  PlatformWorld ledge; ledge.setFakeWindows({{11, QRectF(area.left()+500, area.bottom()-200, 400, 200)}}); ledge.refresh();
  HeroMotion g(&ledge); g.setFeet({area.left()+420, area.bottom()}); g.drop(true); g.setFacingLeft(false);
  HeroMotion::Input in; in.right=true; in.jump=true; g.setInput(in); g.pressJump();
  bool mantled=false; int steps=0;
  while (steps<200 && !(mantled && g.grounded())) { g.step(0.02); ++steps; if (g.mantling()) mantled=true; }
  qInfo()<<"ledge grab: mantled"<<mantled<<"feet"<<g.feet()<<"top"<<area.bottom()-200;
  check(mantled && g.grounded() && std::abs(g.feet().y()-(area.bottom()-200))<1 && g.feet().x()>area.left()+500,
        "jump at a window edge just out of reach grabs the ledge and pulls up");
 }
 {
  // Sprint FSM: a tapped ground dash skids to a stop (Do Sprint Skid ->
  // Skid End 1/2) instead of halting dead; move input cancels the skid.
  PlatformWorld floor; floor.setUseWindows(false); floor.refresh();
  const QPointF start(area.left()+120, area.top()+area.height());
  HeroMotion d(&floor); d.setFeet(start); d.drop(); d.setFacingLeft(false);
  check(d.grounded() && d.pressDash(1),"ground dash starts");
  const double x0=d.feet().x(); int steps=0;
  while (d.dashing() && steps<100) { d.step(0.02); ++steps; }
  const double dashEnd=d.feet().x();
  check(d.skidding(),"tapped dash goes into the sprint skid");
  while (d.skidding() && steps<100) { d.step(0.02); ++steps; }
  qInfo()<<"dash px"<<dashEnd-x0<<"skid px"<<d.feet().x()-dashEnd<<"total s"<<steps*0.02;
  check(d.feet().x()-dashEnd>60 && std::abs(d.vx())<1 && steps*0.02<0.45,"skid slides on, then stops within 0.45 s");
  HeroMotion c(&floor); c.setFeet(start); c.drop(); c.setFacingLeft(false); c.pressDash(1);
  while (c.dashing()) c.step(0.02);
  HeroMotion::Input run; run.left=true; c.setInput(run); c.step(0.02);
  check(!c.skidding() && c.vx()<0,"move input during the skid runs straight away");
 }
 {
  w.setCrestStyle(0);
  const auto ground=[&]{ w.stateMachine->changeState(w.idleState);
    w.motionCore()->setFeet(QPointF(area.center().x(),area.top()+area.height())); w.motionCore()->drop(); waitMs(80); };
  ground();
  check(w.doDash() && w.stateMachine->getCurrentState()==w.dashState,"dash shows the dash clip");
  QElapsedTimer t; t.start();
  while (w.stateMachine->getCurrentState()==w.dashState && t.elapsed()<2000) waitMs(10);
  qInfo()<<"dash + skid visual lasted"<<t.elapsed()<<"ms";
  check(t.elapsed()<600 && w.stateMachine->getCurrentState()==w.idleState,"dash hands back to idle after the skid (no frozen pose)");

  ground();
  { // Menu double jump: the first jump hangs at its top, then the double
    // jump spreads the wings and hangs at its own top.
    w.performState(w.doubleJumpState);
    int hangsBefore=0, hangsAfter=0; bool doubled=false; QElapsedTimer ht; ht.start();
    while (!(ht.elapsed()>100 && w.motionCore()->grounded()) && ht.elapsed()<4000) {
      if (w.stateMachine->getCurrentState()==w.doubleJumpState) doubled=true;
      if (w.motionCore()->airHangPhase()==1) (doubled?hangsAfter:hangsBefore)++;
      waitMs(10); }
    qInfo()<<"air hang ticks before/after double jump"<<hangsBefore<<hangsAfter<<"landed after"<<ht.elapsed()<<"ms";
    check(doubled && hangsBefore>=5 && hangsAfter>=5,"both jumps of the double jump hang in the air");
    waitMs(800);
  }
  ground();
  check(w.doJump(),"jump for double jump"); waitMs(120);
  check(w.doJump() && w.stateMachine->getCurrentState()==w.doubleJumpState,"double jump state");
  waitMs(400);
  const int djFrame=w.doubleJumpState->getMovie()->currentFrameNumber();
  qInfo()<<"double jump frame at 400 ms"<<djFrame;
  check(djFrame>=6 && djFrame<17,"Double Jump clip plays at its own 22 fps");
  { QElapsedTimer lt; lt.start(); while (!w.motionCore()->grounded() && lt.elapsed()<3000) waitMs(10); }
  waitMs(800);

  w.stateMachine->changeState(w.idleState);
  w.motionCore()->setFeet(QPointF(area.center().x(),area.top()+area.height()-400)); w.motionCore()->drop(); waitMs(20);
  check(w.motionCore()->inAir(),"down spike starts in the air");
  w.setFacingLeft(true); w.motionCore()->setFacingLeft(true);
  w.stateMachine->restartState(w.attackDownState); waitMs(40);
  QMovie *dm=w.attackDownState->getMovie();
  check(dm->currentFrameNumber()<3,"down spike starts with DownSpike Antic");
  waitMs(120);
  check(dm->currentFrameNumber()>=3 && dm->currentFrameNumber()<7,"DownSpike thrust follows the antic");
  { QElapsedTimer st; st.start(); while (w.stateMachine->getCurrentState()==w.attackDownState && st.elapsed()<2000) waitMs(10);
    qInfo()<<"down spike visual lasted"<<st.elapsed()+160<<"ms"; }
  check(w.stateMachine->getCurrentState()!=w.attackDownState,"down spike finishes");
  { // A thrust that reaches the floor ends in Downspike Recovery Land.
    w.stateMachine->changeState(w.idleState);
    w.motionCore()->setFeet(QPointF(area.center().x(),area.top()+area.height()-60)); w.motionCore()->drop(); waitMs(10);
    w.stateMachine->restartState(w.attackDownState);
    bool sawLand=false; QElapsedTimer lt; lt.start();
    while (w.stateMachine->getCurrentState()==w.attackDownState && lt.elapsed()<2000) {
      if (dm->currentFrameNumber()>=11) sawLand=true; waitMs(5); }
    check(sawLand,"down spike into the floor plays Downspike Recovery Land"); }

  ground();
  w.stateMachine->restartState(w.attackDashState); waitMs(100);
  QMovie *am=w.attackDashState->getMovie();
  check(am->currentFrameNumber()<4,"dash attack holds Dash Attack Antic for its 0.167 s");
  waitMs(130);
  check(am->currentFrameNumber()>=4 && am->currentFrameNumber()<15,"Dash Attack lunge clip during the stab");
  waitMs(400);
  check(w.stateMachine->getCurrentState()!=w.attackDashState,"dash attack finishes");

  ground();
  w.stateMachine->restartState(w.attackChargedState); waitMs(50);
  check(w.width()>=640,"charged slash canvas holds the slash");
  waitMs(900);
  check(w.stateMachine->getCurrentState()!=w.attackChargedState,"charged slash finishes");
 }
 {
  // Every clip the generated action timelines reference is bundled.
  check(w.colorGrade()==QStringLiteral("bone_01"),"Silksong colour grade is on by default");
  w.setColorGrade("off"); check(w.colorGrade().isEmpty(),"colour grade can be switched off");
  w.setColorGrade("bone_01");
  { // The worker grades the shown GIF; its frames then come from the cache.
    ColorGrade::instance().waitForDone();
    QPoint off; const QImage g=ColorGrade::instance().grade(QImage(":/gifs/idle.webp"),&off);
    check(!g.isNull() && off.x()>0,"idle frame is graded and cropped to the sprite");
    const QImage raw=QImage(":/gifs/idle.webp").convertToFormat(QImage::Format_ARGB32);
    int redder=0,count=0;
    for (int y=0;y<raw.height();++y) for (int x=0;x<raw.width();++x) {
      const QRgb a=raw.pixel(x,y); if (qAlpha(a)<255||qRed(a)<90||qRed(a)<qGreen(a)+40) continue;
      const QRgb b=g.pixel(x-off.x(),y-off.y()); ++count; if (qRed(b)-qGreen(b)>qRed(a)-qGreen(a)) ++redder; }
    qInfo()<<"cloak pixels"<<count<<"more saturated"<<redder;
    check(count>100 && redder>count*0.9,"cloak is more saturated, as in game");
  }
  QFile f(":/gifs/crest-actions.json"); check(f.open(QIODevice::ReadOnly),"crest-actions.json bundled");
  const QJsonObject clips=QJsonDocument::fromJson(f.readAll()).object()["clips"].toObject();
  bool all=!clips.isEmpty();
  for (const auto &c:clips) all=all && QFile::exists(":/audio/game/"+c.toObject()["file"].toString());
  check(all,"game audio clips bundled");
 }
 auto tray = w.findChild<TrayIcon*>();
 check(tray && tray->contextMenu(), "recovery menu is available");
 QAction *recover = nullptr;
 for (QAction *action : tray->contextMenu()->actions())
  if (action->text()==QStringLiteral("找回 Hornet")) recover=action;
 check(recover != nullptr, "recovery action is present");
 w.motionCore()->setFeet({area.left()-5000, area.top()-5000});
 recover->trigger(); waitMs(40);
 check(w.isVisible() && area.adjusted(-1,-1,1,1).contains(w.motionCore()->feet().toPoint()),
       "recovery returns Hornet to the primary screen");
 // Placement should give visible feedback, stay on-screen at either side,
 // and return Hornet to the same floor point when leaving.
 for (double x : {area.left()+40, area.center().x(), area.right()-40}) {
  const QPointF anchor(x, area.top()+area.height());
  w.motionCore()->setFeet(anchor); w.motionCore()->drop();
  check(w.motionCore()->grounded(), "placement starts from a floor");
  w.setHomeAnchorHere(); waitMs(700);
  check(w.homeMode(), "placing Bellhome immediately opens it");
  check(area.contains(QRectF(w.geometry())), "Bellhome stays on the selected screen");
  if (x == area.center().x())
   check(std::abs((w.x()+120)-x)<2 && std::abs((w.y()+498)-anchor.y())<2,
         "door aligns and complete room fits above the floor");
  check(w.size() == QSize(417,498), "the complete room is visible");
  w.setHomeMode(false); waitMs(600);
  check(!w.homeMode() && std::abs(w.motionCore()->feet().x()-x)<2,
        "leaving Bellhome returns to the placement point");
 }
 w.setHomeMode(true); waitMs(700);
 check(w.homeMode(),"Bellhome entered");
 for (State *state:{w.homeState,w.homeWakeState,w.homeSitState}) {
  w.stateMachine->changeState(state); waitMs(100);
  QImage frame=state->getMovie()->currentImage().convertToFormat(QImage::Format_ARGB32);
  check(!frame.isNull(),"Bellhome frame decoded");
  int opaque=0; for(int y=0;y<frame.height();++y) for(int x=0;x<frame.width();++x) if(qAlpha(frame.pixel(x,y))>128) ++opaque;
  check(opaque>100000,"furnished room remains visible in each home state");
  int soft = 0;
  for (int y=0; y<frame.height(); ++y) for (int x=0; x<frame.width(); ++x) {
   int alpha=qAlpha(frame.pixel(x,y)); if (alpha>0 && alpha<255) ++soft;
  }
  check(soft>1000, "home animation preserves smooth transparent edges");
  w.grab().save(QString("/tmp/hornet-%1.png").arg(state->getName()));
 }
 w.stateMachine->changeState(w.homeWakeState); waitMs(1200);
 check(w.stateMachine->getCurrentState()==w.homeSitState,
       "wake animation completes and enters seated loop");
 w.setHomeMode(false); waitMs(600); check(!w.homeMode(),"Bellhome exit");
 check(w.alwaysOnTop() && w.windowFlags().testFlag(Qt::WindowStaysOnTopHint),
       "topmost survives entering and leaving Bellhome");
 w.setAlwaysOnTop(false);
 check(!w.alwaysOnTop() && !w.windowFlags().testFlag(Qt::WindowStaysOnTopHint),
       "topmost can be disabled");
 qInfo()<<"ALL CHECKS PASSED";
}
