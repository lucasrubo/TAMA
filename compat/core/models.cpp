#include "models.h"

#include <QJSValue>

#include <algorithm>

namespace {
constexpr int kModelDataRole = Qt::UserRole + 1;
}

// --- ObjectModel ---------------------------------------------------------------

int ObjectModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_values.size());
}

QVariant ObjectModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_values.size())
        return {};
    if (role == kModelDataRole || role == Qt::DisplayRole)
        return QVariant::fromValue(m_values.at(index.row()));
    return {};
}

QHash<int, QByteArray> ObjectModel::roleNames() const
{
    return { { kModelDataRole, "modelData" } };
}

void ObjectModel::insertObject(QObject *object, int index)
{
    if (!object || m_values.contains(object))
        return;
    const qsizetype at = (index < 0 || index > m_values.size()) ? m_values.size() : index;
    emit objectInsertedPre(object, at);
    beginInsertRows({}, int(at), int(at));
    m_values.insert(at, object);
    endInsertRows();
    connect(object, &QObject::destroyed, this, [this, object] { removeObject(object); });
    emit objectInsertedPost(object, at);
    emit valuesChanged();
}

void ObjectModel::removeObject(QObject *object)
{
    const qsizetype at = m_values.indexOf(object);
    if (at < 0)
        return;
    emit objectRemovedPre(object, at);
    beginRemoveRows({}, int(at), int(at));
    m_values.removeAt(at);
    endRemoveRows();
    disconnect(object, &QObject::destroyed, this, nullptr);
    emit objectRemovedPost(object, at);
    emit valuesChanged();
}

void ObjectModel::clear()
{
    while (!m_values.isEmpty())
        removeObject(m_values.last());
}

void ObjectModel::setObjects(const QList<QObject *> &objects)
{
    QList<QObject *> next;
    for (QObject *o : objects)
        if (o && !next.contains(o))
            next << o;
    if (next == m_values)
        return;
    beginResetModel();
    for (QObject *o : std::as_const(m_values))
        disconnect(o, &QObject::destroyed, this, nullptr);
    m_values = next;
    for (QObject *o : std::as_const(m_values))
        connect(o, &QObject::destroyed, this, [this, o] { removeObject(o); });
    endResetModel();
    emit valuesChanged();
}

// --- ScriptModel -----------------------------------------------------------------

int ScriptModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_values.size());
}

QVariant ScriptModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_values.size())
        return {};
    if (role == kModelDataRole || role == Qt::DisplayRole)
        return m_values.at(index.row());
    return {};
}

QHash<int, QByteArray> ScriptModel::roleNames() const
{
    return { { kModelDataRole, "modelData" } };
}

void ScriptModel::setObjectProp(const QString &prop)
{
    if (m_objectProp == prop)
        return;
    m_objectProp = prop;
    emit objectPropChanged();
}

bool ScriptModel::same(const QVariant &a, const QVariant &b) const
{
    if (!m_objectProp.isEmpty()) {
        const auto key = [this](const QVariant &v) -> QVariant {
            if (v.metaType() == QMetaType::fromType<QVariantMap>())
                return v.toMap().value(m_objectProp);
            if (QObject *o = v.value<QObject *>())
                return o->property(m_objectProp.toUtf8().constData());
            if (v.metaType() == QMetaType::fromType<QJSValue>())
                return v.value<QJSValue>().property(m_objectProp).toVariant();
            return v;
        };
        return key(a) == key(b);
    }
    return a == b;
}

void ScriptModel::setValues(const QVariantList &next)
{
    // 1) Remove o que não existe mais.
    for (qsizetype i = m_values.size() - 1; i >= 0; --i) {
        const QVariant &old = m_values.at(i);
        const bool kept = std::any_of(next.begin(), next.end(), [&](const QVariant &n) { return same(old, n); });
        if (!kept) {
            beginRemoveRows({}, int(i), int(i));
            m_values.removeAt(i);
            endRemoveRows();
        }
    }
    // 2) Alinha na ordem nova: mantém, move ou insere.
    for (qsizetype i = 0; i < next.size(); ++i) {
        if (i < m_values.size() && same(m_values.at(i), next.at(i))) {
            if (!(m_values.at(i) == next.at(i))) {
                m_values[i] = next.at(i);
                const QModelIndex idx = index(int(i));
                emit dataChanged(idx, idx);
            }
            continue;
        }
        qsizetype found = -1;
        for (qsizetype j = i + 1; j < m_values.size(); ++j) {
            if (same(m_values.at(j), next.at(i))) {
                found = j;
                break;
            }
        }
        if (found >= 0) {
            beginMoveRows({}, int(found), int(found), {}, int(i));
            m_values.move(found, i);
            endMoveRows();
            if (!(m_values.at(i) == next.at(i))) {
                m_values[i] = next.at(i);
                const QModelIndex idx = index(int(i));
                emit dataChanged(idx, idx);
            }
        } else {
            beginInsertRows({}, int(i), int(i));
            m_values.insert(i, next.at(i));
            endInsertRows();
        }
    }
    // 3) Sobras no fim (duplicatas que diminuíram).
    if (m_values.size() > next.size()) {
        beginRemoveRows({}, int(next.size()), int(m_values.size() - 1));
        m_values.resize(next.size());
        endRemoveRows();
    }
    emit valuesChanged();
}
