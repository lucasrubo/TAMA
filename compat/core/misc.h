#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <QQuickItem>

// `ElapsedTimer` do Quickshell: tempo desde a criação ou o último restart().
// elapsed()/restart() em segundos (fracionários); *Ms e *Ns nas outras unidades.
class ElapsedTimer : public QObject
{
    Q_OBJECT
    QML_ELEMENT

public:
    explicit ElapsedTimer(QObject *parent = nullptr);

    Q_INVOKABLE qreal elapsed() const;
    Q_INVOKABLE qreal restart();
    Q_INVOKABLE qint64 elapsedMs() const;
    Q_INVOKABLE qint64 restartMs();
    Q_INVOKABLE qint64 elapsedNs() const;
    Q_INVOKABLE qint64 restartNs();

private:
    QElapsedTimer m_timer;
};

// `SystemClock` do Quickshell: hora atual, atualizada na virada de cada
// hora/minuto/segundo conforme `precision`.
class SystemClock : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(Enum precision READ precision WRITE setPrecision NOTIFY precisionChanged)
    Q_PROPERTY(QDateTime date READ date NOTIFY dateChanged)
    Q_PROPERTY(int hours READ hours NOTIFY hoursChanged)
    Q_PROPERTY(int minutes READ minutes NOTIFY minutesChanged)
    Q_PROPERTY(int seconds READ seconds NOTIFY secondsChanged)

public:
    enum Enum { Hours = 1, Minutes = 2, Seconds = 3 };
    Q_ENUM(Enum)

    explicit SystemClock(QObject *parent = nullptr);

    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);
    Enum precision() const { return m_precision; }
    void setPrecision(Enum precision);
    QDateTime date() const { return m_date; }
    int hours() const { return m_date.time().hour(); }
    int minutes() const { return m_precision >= Minutes ? m_date.time().minute() : 0; }
    int seconds() const { return m_precision >= Seconds ? m_date.time().second() : 0; }

    void classBegin() override {}
    void componentComplete() override;

signals:
    void enabledChanged();
    void precisionChanged();
    void dateChanged();
    void hoursChanged();
    void minutesChanged();
    void secondsChanged();

private:
    void tick();

    QTimer m_timer;
    QDateTime m_date;
    Enum m_precision = Seconds;
    bool m_enabled = true;
};

// `TransformWatcher` do Quickshell: avisa (transformChanged) quando a posição
// relativa entre os itens `a` e `b` pode ter mudado — x/y/escala/rotação/pai de
// qualquer ancestral de um dos dois. `transform` é só a dependência reativa.
class TransformWatcher : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *a READ a WRITE setA NOTIFY aChanged)
    Q_PROPERTY(QQuickItem *b READ b WRITE setB NOTIFY bChanged)
    Q_PROPERTY(QQuickItem *commonParent READ commonParent WRITE setCommonParent NOTIFY commonParentChanged)
    Q_PROPERTY(QObject *transform READ transform NOTIFY transformChanged)

public:
    explicit TransformWatcher(QObject *parent = nullptr) : QObject(parent) {}

    QQuickItem *a() const { return m_a; }
    void setA(QQuickItem *item);
    QQuickItem *b() const { return m_b; }
    void setB(QQuickItem *item);
    QQuickItem *commonParent() const { return m_commonParent; }
    void setCommonParent(QQuickItem *item);
    QObject *transform() const { return nullptr; }

signals:
    void aChanged();
    void bChanged();
    void commonParentChanged();
    void transformChanged();

private:
    void rewire();
    void watchChain(QQuickItem *item);

    QPointer<QQuickItem> m_a;
    QPointer<QQuickItem> m_b;
    QPointer<QQuickItem> m_commonParent;
    QList<QMetaObject::Connection> m_connections;
};
