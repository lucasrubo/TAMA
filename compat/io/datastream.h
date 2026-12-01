#pragma once

#include <QObject>
#include <QStringDecoder>
#include <QtQml/qqmlregistration.h>

// Base dos leitores de saída de Process (stdout/stderr).
class DataStreamParser : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("DataStreamParser é abstrato; use StdioCollector ou SplitParser")

public:
    explicit DataStreamParser(QObject *parent = nullptr) : QObject(parent) {}

    // Chamados pelo Process: reset() no início, feed() por bloco, finish() no fim.
    virtual void reset() {}
    virtual void feed(const QByteArray &data) { Q_UNUSED(data) }
    virtual void finish() {}
};

// Junta toda a saída; `text` fica pronto em streamFinished.
class StdioCollector : public DataStreamParser
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString text READ text NOTIFY dataChanged)
    Q_PROPERTY(QByteArray data READ data NOTIFY dataChanged)
    Q_PROPERTY(bool waitForEnd READ waitForEnd WRITE setWaitForEnd NOTIFY waitForEndChanged)

public:
    using DataStreamParser::DataStreamParser;

    QString text() const { return QString::fromUtf8(m_data); }
    QByteArray data() const { return m_data; }
    bool waitForEnd() const { return m_waitForEnd; }
    void setWaitForEnd(bool wait);

    void reset() override;
    void feed(const QByteArray &data) override;
    void finish() override;

signals:
    void dataChanged();
    void waitForEndChanged();
    void streamFinished();

private:
    QByteArray m_buffer;
    QByteArray m_data;
    bool m_waitForEnd = true;
};

// Divide a saída em `splitMarker` (padrão "\n") e emite read() por pedaço.
class SplitParser : public DataStreamParser
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString splitMarker READ splitMarker WRITE setSplitMarker NOTIFY splitMarkerChanged)

public:
    using DataStreamParser::DataStreamParser;

    QString splitMarker() const { return m_marker; }
    void setSplitMarker(const QString &marker);

    void reset() override;
    void feed(const QByteArray &data) override;
    void finish() override;

signals:
    void splitMarkerChanged();
    void read(const QString &data);

private:
    QString m_marker = QStringLiteral("\n");
    QString m_buffer;
    QStringDecoder m_decoder{QStringDecoder::Utf8};
};
