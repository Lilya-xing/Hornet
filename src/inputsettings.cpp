#include "inputsettings.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QComboBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QSet>

InputSettings::InputSettings()
{
    reset();
    load();
}

int InputSettings::key(Action action) const
{
    return keys.value(int(action), defaultKey(action));
}

void InputSettings::setKey(Action action, int combined)
{
    keys[int(action)] = combined;
}

int InputSettings::mouseButton(Action action) const
{
    return mouseButtons.value(int(action), int(Qt::NoButton));
}

void InputSettings::setMouseButton(Action action, int button)
{
    mouseButtons[int(action)] = button;
}

void InputSettings::reset()
{
    keys.clear();
    mouseButtons.clear();
    for (int i = 0; i < ActionCount; ++i)
        keys[i] = defaultKey(Action(i));
}

void InputSettings::load()
{
    QSettings settings;
    settings.beginGroup("Input/Keyboard");
    for (int i = 0; i < ActionCount; ++i) {
        const QString value = QString::number(i);
        if (settings.contains(value))
            keys[i] = settings.value(value).toInt();
    }
    settings.endGroup();
    settings.beginGroup("Input/Mouse");
    for (int i = 0; i < ActionCount; ++i)
        mouseButtons[i] = settings.value(QString::number(i), int(Qt::NoButton)).toInt();
    settings.endGroup();
}

void InputSettings::save() const
{
    QSettings settings;
    settings.beginGroup("Input/Keyboard");
    for (int i = 0; i < ActionCount; ++i)
        settings.setValue(QString::number(i), keys.value(i, defaultKey(Action(i))));
    settings.endGroup();
    settings.beginGroup("Input/Mouse");
    for (int i = 0; i < ActionCount; ++i)
        settings.setValue(QString::number(i), mouseButtons.value(i, int(Qt::NoButton)));
    settings.endGroup();
    settings.sync();
}

QString InputSettings::name(Action action)
{
    static const QString names[] = {
        QStringLiteral("向左移动"), QStringLiteral("向右移动"), QStringLiteral("跳跃"),
        QStringLiteral("冲刺"), QStringLiteral("普通攻击"), QStringLiteral("攻击变体"),
        QStringLiteral("向上（配合攻击键）"), QStringLiteral("向下（配合攻击键）"), QStringLiteral("格挡姿态"),
        QStringLiteral("缚丝"), QStringLiteral("纹章动作 1"), QStringLiteral("纹章动作 2"),
        QStringLiteral("纹章动作 3"), QStringLiteral("飞针牵引冲刺（通用）"),
        QStringLiteral("进入 / 离开钟居"), QStringLiteral("挑战（嘲讽）")
    };
    return action >= 0 && action < ActionCount ? names[int(action)] : QString();
}

int InputSettings::defaultKey(Action action)
{
    return presetKey(PetPreset, action);
}

int InputSettings::presetKey(Preset preset, Action action)
{
    // PetPreset: the original WASD layout of this pet.
    static const int pet[] = {
        Qt::Key_A, Qt::Key_D, Qt::Key_Space, Qt::Key_Shift,
        Qt::Key_J, Qt::Key_K, Qt::Key_W, Qt::Key_S,
        Qt::Key_L, Qt::Key_E, Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_R,
        Qt::Key_H, Qt::Key_T
    };
    // SilksongPreset: the game's default keyboard layout -- arrows to move
    // and aim, Z jump, X attack, C dash/sprint, A bind, S harpoon, F tool,
    // V taunt (InputHandler.MapDefaultKeyboardLayout).
    // Actions the game has no key for get nearby free keys.
    static const int silksong[] = {
        Qt::Key_Left, Qt::Key_Right, Qt::Key_Z, Qt::Key_C,
        Qt::Key_X, 0, Qt::Key_Up, Qt::Key_Down,
        Qt::Key_D, Qt::Key_A, Qt::Key_F, Qt::Key_G, Qt::Key_R, Qt::Key_S,
        Qt::Key_H, Qt::Key_V
    };
    static_assert(sizeof(pet) / sizeof(pet[0]) == ActionCount, "pet preset size");
    static_assert(sizeof(silksong) / sizeof(silksong[0]) == ActionCount, "silksong preset size");
    if (action < 0 || action >= ActionCount)
        return 0;
    return preset == SilksongPreset ? silksong[int(action)] : pet[int(action)];
}

int InputSettings::fromEvent(int key, Qt::KeyboardModifiers modifiers)
{
    // Only retain modifiers that can be deliberately bound.  Lock and keypad
    // state must not make a binding stop matching later.
    const auto relevant = modifiers & (Qt::ShiftModifier | Qt::ControlModifier |
                                       Qt::AltModifier | Qt::MetaModifier);
    if (key == Qt::Key_Shift || key == Qt::Key_Control ||
        key == Qt::Key_Alt || key == Qt::Key_Meta)
        return key;
    return key | int(relevant);
}

QString InputSettings::display(int combined)
{
    return QKeySequence(combined).toString(QKeySequence::NativeText);
}

KeyBindingDialog::KeyBindingDialog(InputSettings *settings, QWidget *parent)
    : QDialog(parent), settings(settings)
{
    setWindowTitle(QStringLiteral("键位绑定"));
    setModal(true);
    auto *layout = new QVBoxLayout(this);
    auto *hint = new QLabel(QStringLiteral(
        "键盘与鼠标可同时绑定同一动作。操作与游戏一致：连按攻击会交替两种斩击；按住攻击约 0.85 秒后松开为蓄力斩；"
        "冲刺或疾跑中攻击为冲刺攻击；空中按住下再攻击为下劈；冲刺后继续按住冲刺键为疾跑；跳跃键按得越久跳得越高；"
        "贴墙时按跳跃为蹬墙跳，按住朝墙方向或上可攀爬窗口边框。站在钟居门口按上或“进入/离开钟居”键可进出钟居。挑战（嘲讽）只能在地面上进行。"
        "Esc 固定退出控制，不能绑定。鼠标右键绑定后，先按 Esc 再打开菜单。"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    for (int i = 0; i < InputSettings::ActionCount; ++i) {
        auto *edit = new QKeySequenceEdit(QKeySequence(settings->key(InputSettings::Action(i))), this);
        edit->setMaximumSequenceLength(1);
        auto *mouse = new QComboBox(this);
        mouse->addItem(QStringLiteral("不绑定鼠标"), int(Qt::NoButton));
        mouse->addItem(QStringLiteral("鼠标左键"), int(Qt::LeftButton));
        mouse->addItem(QStringLiteral("鼠标右键"), int(Qt::RightButton));
        mouse->addItem(QStringLiteral("鼠标中键"), int(Qt::MiddleButton));
        mouse->addItem(QStringLiteral("鼠标侧键：后退"), int(Qt::BackButton));
        mouse->addItem(QStringLiteral("鼠标侧键：前进"), int(Qt::ForwardButton));
        mouse->setCurrentIndex(qMax(0, mouse->findData(settings->mouseButton(InputSettings::Action(i)))));
        mouseEditors.append(mouse);
        auto *row = new QHBoxLayout;
        row->addWidget(edit);
        row->addWidget(mouse);
        form->addRow(InputSettings::name(InputSettings::Action(i)), row);
        editors.append(edit);
    }
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *reset = buttons->addButton(QStringLiteral("桌宠默认（WASD）"), QDialogButtonBox::ResetRole);
    connect(reset, &QPushButton::clicked, this, &KeyBindingDialog::resetDefaults);
    auto *silksong = buttons->addButton(QStringLiteral("丝之歌默认键位"), QDialogButtonBox::ResetRole);
    connect(silksong, &QPushButton::clicked, this, [this] { applyPreset(InputSettings::SilksongPreset); });
    connect(buttons, &QDialogButtonBox::accepted, this, &KeyBindingDialog::applyAndClose);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(640, 640);
}

void KeyBindingDialog::resetDefaults()
{
    applyPreset(InputSettings::PetPreset);
}

void KeyBindingDialog::applyPreset(int preset)
{
    for (int i = 0; i < editors.size(); ++i) {
        const int key = InputSettings::presetKey(InputSettings::Preset(preset), InputSettings::Action(i));
        editors[i]->setKeySequence(key ? QKeySequence(key) : QKeySequence());
        mouseEditors[i]->setCurrentIndex(0);
    }
}

void KeyBindingDialog::applyAndClose()
{
    QSet<int> usedKeys, usedMouse;
    QList<int> newKeys;
    for (int i = 0; i < editors.size(); ++i) {
        const QKeySequence sequence = editors[i]->keySequence();
        const int key = sequence.isEmpty() ? 0 : sequence[0].toCombined();
        const int mouse = mouseEditors[i]->currentData().toInt();
        if ((key & ~int(Qt::KeyboardModifierMask)) == Qt::Key_Escape) {
            QMessageBox::warning(this, QStringLiteral("保留按键"), QStringLiteral("Esc 用于退出键鼠控制，请选择其他按键。"));
            return;
        }
        if ((key && usedKeys.contains(key)) || (mouse && usedMouse.contains(mouse))) {
            QMessageBox::warning(this, QStringLiteral("绑定冲突"), QStringLiteral("同一个键不能绑定多个动作，请调整后保存。"));
            return;
        }
        if (key) usedKeys.insert(key);
        if (mouse) usedMouse.insert(mouse);
        newKeys.append(key);
    }
    for (int i = 0; i < editors.size(); ++i) {
        settings->setKey(InputSettings::Action(i), newKeys[i]);
        settings->setMouseButton(InputSettings::Action(i), mouseEditors[i]->currentData().toInt());
    }
    settings->save();
    accept();
}
