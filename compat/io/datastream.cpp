#include "datastream.h"

#include <QPointer>

void StdioCollector::setWaitForEnd(bool wait)
{
    if (m_waitForEnd == wait)
        return;
    m_waitForEnd = wait;
    emit waitForEndChanged();
}

void StdioCollector::reset()
{
    m_buffer.clear();
}

void StdioCollector::feed(const QByteArray &data)
{
    m_buffer += data;
    if (!m_waitForEnd) {
        m_data = m_buffer;
        emit dataChanged();
    }
}

void StdioCollector::finish()
{
    m_data = m_buffer;
    m_buffer.clear();
    emit dataChanged();
    emit streamFinished();
}

void SplitParser::setSplitMarker(const QString &marker)
{
    if (m_marker == marker)
        return;
    m_marker = marker;
    emit splitMarkerChanged();
}

void SplitParser::reset()
{
    m_buffer.clear();
    m_decoder.resetState();
}

void SplitParser::feed(const QByteArray &data)
{
    m_buffer += m_decoder.decode(data);
    if (m_marker.isEmpty()) {
        const QString chunk = std::exchange(m_buffer, QString());
        if (!chunk.isEmpty())
            emit read(chunk);
        return;
    }
    QPointer<SplitParser> self(this);
    qsizetype at;
    while (self && (at = m_buffer.indexOf(m_marker)) >= 0) {
        const QString piece = m_buffer.left(at);
        m_buffer.remove(0, at + m_marker.size());
        emit read(piece);
    }
}

void SplitParser::finish()
{
    m_buffer += m_decoder.decode(QByteArray());
    if (!m_buffer.isEmpty())
        emit read(std::exchange(m_buffer, QString()));
}
