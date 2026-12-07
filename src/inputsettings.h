#ifndef INPUTSETTINGS_H
#define INPUTSETTINGS_H

#include <QDialog>
#include <QHash>
#include <QKeySequence>

class QKeySequenceEdit;
class QComboBox;

class InputSettings
{
public:
    enum Action {
        MoveLeft = 0,
        MoveRight,
        Jump,
        Dash,
        Attack,
        AttackAlt,
        LookUp,
        LookDown,
        Defence,
        Bind,
        Special1,
        Special2,
        Special3,
        NeedleThrow,
        Interact,
        Taunt,          // appended: saved bindings are stored by index
        ActionCount
    };

    InputSettings();
    int key(Action action) const;
    void setKey(Action action, int combined);
    int mouseButton(Action action) const;
    void setMouseButton(Action action, int button);
    void load();
    void save() const;
    void reset();
    static QString name(Action action);
    enum Preset { PetPreset = 0, SilksongPreset };
    static int defaultKey(Action action);
    static int presetKey(Preset preset, Action action);
    static int fromEvent(int key, Qt::KeyboardModifiers modifiers);
    static QString display(int combined);

private:
    QHash<int, int> keys;
    QHash<int, int> mouseButtons;
};

class KeyBindingDialog : public QDialog
{
    Q_OBJECT
public:
    explicit KeyBindingDialog(InputSettings *settings, QWidget *parent = nullptr);

private slots:
    void resetDefaults();
    void applyPreset(int preset);
    void applyAndClose();

private:
    InputSettings *settings;
    QList<QKeySequenceEdit *> editors;
    QList<QComboBox *> mouseEditors;
};

#endif
