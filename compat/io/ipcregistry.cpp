#include "ipcregistry.h"

#include "ipchandler.h"

#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocale>
#include <QMetaMethod>
#include <QQmlEngine>
#include <QQmlError>
#include <QRegularExpression>
#include <QVariant>

#include <algorithm>
#include <vector>

namespace v2::ipc {

namespace {

enum class Kind { String, Int, Bool, Real, Variant, JsValue, Unsupported };

Kind kindOf(QMetaType t)
{
    switch (t.id()) {
    case QMetaType::QString: return Kind::String;
    case QMetaType::Int: return Kind::Int;
    case QMetaType::Bool: return Kind::Bool;
    case QMetaType::Double: return Kind::Real;
    case QMetaType::QVariant: return Kind::Variant;
    default: break;
    }
    if (t == QMetaType::fromType<QJSValue>())
        return Kind::JsValue;
    return Kind::Unsupported;
}

bool callable(const QMetaMethod &m)
{
    return (m.methodType() == QMetaMethod::Method || m.methodType() == QMetaMethod::Slot)
        && m.access() == QMetaMethod::Public;
}

// Métodos chamáveis do handler: só os declarados além do IpcHandler (e do QObject).
QList<QMetaMethod> ownMethods(const IpcHandler *h)
{
    QList<QMetaMethod> out;
    if (!h)
        return out;
    const QMetaObject *mo = h->metaObject();
    for (int i = IpcHandler::staticMetaObject.methodCount(); i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (callable(m))
            out << m;
    }
    return out;
}

QString resultText(const QVariant &v)
{
    if (!v.isValid() || v.isNull())
        return {};
    QVariant value = v;
    if (value.metaType() == QMetaType::fromType<QJSValue>())
        value = value.value<QJSValue>().toVariant();
    switch (value.metaType().id()) {
    case QMetaType::Bool: return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QMetaType::Double:
    case QMetaType::Float: return QString::number(value.toDouble(), 'g', QLocale::FloatingPointShortest);
    case QMetaType::QString: return value.toString();
    default: break;
    }
    if (value.canConvert<QVariantMap>() || value.canConvert<QVariantList>()) {
        const QJsonValue json = QJsonValue::fromVariant(value);
        if (json.isArray())
            return QString::fromUtf8(QJsonDocument(json.toArray()).toJson(QJsonDocument::Compact));
        if (json.isObject())
            return QString::fromUtf8(QJsonDocument(json.toObject()).toJson(QJsonDocument::Compact));
    }
    if (value.canConvert<QString>())
        return value.toString();
    return QStringLiteral("[%1]").arg(QString::fromLatin1(value.typeName()));
}

QString signature(const QMetaMethod &m)
{
    QStringList params;
    const QList<QByteArray> names = m.parameterNames();
    for (int i = 0; i < m.parameterCount(); ++i) {
        const QString name = i < names.size() && !names[i].isEmpty() ? QString::fromUtf8(names[i])
                                                                    : QStringLiteral("arg%1").arg(i);
        params << name + QStringLiteral(": ")
                      + IpcRegistry::qmlTypeName(QString::fromLatin1(m.parameterMetaType(i).name()));
    }
    return QStringLiteral("%1(%2): %3")
        .arg(QString::fromUtf8(m.name()), params.join(QStringLiteral(", ")),
             IpcRegistry::qmlTypeName(QString::fromLatin1(m.typeName())));
}

} // namespace

IpcRegistry *IpcRegistry::instance()
{
    // Nunca destruído: handlers podem morrer no fim do programa, depois dos estáticos.
    static IpcRegistry *const registry = new IpcRegistry;
    return registry;
}

QString IpcRegistry::qmlTypeName(const QString &cppType)
{
    if (cppType == QLatin1String("QString"))
        return QStringLiteral("string");
    if (cppType == QLatin1String("double"))
        return QStringLiteral("real");
    if (cppType == QLatin1String("QVariant") || cppType == QLatin1String("QJSValue"))
        return QStringLiteral("var");
    if (cppType == QLatin1String("QUrl"))
        return QStringLiteral("url");
    if (cppType.isEmpty())
        return QStringLiteral("void");
    return cppType;
}

void IpcRegistry::add(IpcHandler *h)
{
    if (!h)
        return;
    m_handlers.removeAll(nullptr);
    if (!m_handlers.contains(h))
        m_handlers << h;
    checkDuplicate(h);
}

void IpcRegistry::remove(IpcHandler *h)
{
    m_handlers.removeAll(h);
    m_handlers.removeAll(nullptr);
    m_warned.remove(h);
}

void IpcRegistry::update(IpcHandler *h)
{
    checkDuplicate(h);
}

void IpcRegistry::checkDuplicate(IpcHandler *h)
{
    if (!h || !h->enabled() || h->target().isEmpty())
        return;
    IpcHandler *winner = active(h->target());
    if (winner && winner != h && m_warned.value(h) != h->target()) {
        m_warned.insert(h, h->target());
        qWarning().noquote() << "IpcHandler: target" << h->target()
                             << "already registered; this handler is ignored while the first one exists";
    }
}

IpcHandler *IpcRegistry::active(const QString &target) const
{
    if (target.isEmpty())
        return nullptr;
    for (const auto &h : m_handlers)
        if (h && h->enabled() && h->target() == target)
            return h;
    return nullptr;
}

QStringList IpcRegistry::targets() const
{
    QStringList out;
    for (const auto &h : m_handlers)
        if (h && h->enabled() && !h->target().isEmpty() && !out.contains(h->target()))
            out << h->target();
    std::sort(out.begin(), out.end());
    return out;
}

QList<FunctionInfo> IpcRegistry::functions(const QString &target) const
{
    QList<FunctionInfo> out;
    for (const QMetaMethod &m : ownMethods(active(target))) {
        FunctionInfo f;
        f.name = QString::fromUtf8(m.name());
        for (int i = 0; i < m.parameterCount(); ++i)
            f.paramTypes << QString::fromLatin1(m.parameterMetaType(i).name());
        for (const QByteArray &n : m.parameterNames())
            f.paramNames << QString::fromUtf8(n);
        f.returnType = QString::fromLatin1(m.typeName());
        if (f.returnType.isEmpty())
            f.returnType = QStringLiteral("void");
        out << f;
    }
    return out;
}

QString IpcRegistry::describe() const
{
    QString out;
    for (const QString &t : targets()) {
        out += QStringLiteral("target %1\n").arg(t);
        for (const QMetaMethod &m : ownMethods(active(t)))
            out += QStringLiteral("  function %1\n").arg(signature(m));
    }
    return out;
}

IpcRegistry::Result IpcRegistry::call(const QString &target, const QString &function, const QStringList &args)
{
    IpcHandler *h = active(target);
    if (!h)
        return {false, QStringLiteral("no target named \"%1\"").arg(target)};
    QMetaMethod method;
    for (const QMetaMethod &m : ownMethods(h)) {
        if (QString::fromUtf8(m.name()) == function) {
            method = m;
            break;
        }
    }
    if (!method.isValid())
        return {false, QStringLiteral("target \"%1\" has no function \"%2\"").arg(target, function)};
    const QString fn = QStringLiteral("%1.%2").arg(target, signature(method));
    if (args.size() != method.parameterCount())
        return {false, QStringLiteral("%1 takes %2 argument(s), got %3")
                           .arg(fn)
                           .arg(method.parameterCount())
                           .arg(args.size())};

    // Converte tudo antes de chamar: um argumento ruim nunca chega na função.
    struct Arg {
        QVariant value;   // tipos simples: data() é o argumento
        QVariant variant; // parâmetro QVariant: o próprio objeto
        QJSValue js;      // parâmetro QJSValue
        Kind kind = Kind::Unsupported;
    };
    std::vector<Arg> conv(size_t(args.size()));
    for (int i = 0; i < int(args.size()); ++i) {
        const QString &text = args[i];
        const QString typeName = QString::fromLatin1(method.parameterMetaType(i).name());
        Arg &a = conv[size_t(i)];
        a.kind = kindOf(method.parameterMetaType(i));
        bool ok = true;
        switch (a.kind) {
        case Kind::String: a.value = text; break;
        case Kind::Int: a.value = text.trimmed().toInt(&ok); break;
        case Kind::Real: {
            const double d = text.trimmed().toDouble(&ok);
            ok = ok && qIsFinite(d); // nan/inf não
            a.value = d;
            break;
        }
        case Kind::Bool: {
            const QString t = text.trimmed().toLower();
            ok = t == QLatin1String("true") || t == QLatin1String("false") || t == QLatin1String("1")
                || t == QLatin1String("0");
            a.value = t == QLatin1String("true") || t == QLatin1String("1");
            break;
        }
        case Kind::Variant: a.variant = text; break;
        case Kind::JsValue: a.js = QJSValue(text); break;
        case Kind::Unsupported:
            return {false, QStringLiteral("%1: unsupported parameter type %2 (supported: string, int, bool, real, var)")
                               .arg(fn, typeName)};
        }
        if (!ok)
            return {false, QStringLiteral("%1: argument %2 (\"%3\") is not a valid %4")
                               .arg(fn)
                               .arg(i + 1)
                               .arg(text, qmlTypeName(typeName))};
    }

    std::vector<void *> argv(conv.size() + 1, nullptr);
    const QMetaType rt = method.returnMetaType();
    QVariant ret, retVariant;
    QJSValue retJs;
    if (rt.id() == QMetaType::QVariant) {
        argv[0] = &retVariant;
    } else if (rt == QMetaType::fromType<QJSValue>()) {
        argv[0] = &retJs;
    } else if (rt.isValid() && rt.id() != QMetaType::Void) {
        ret = QVariant(rt);
        argv[0] = ret.data();
    }
    for (size_t i = 0; i < conv.size(); ++i) {
        Arg &a = conv[i];
        argv[i + 1] = a.kind == Kind::Variant ? static_cast<void *>(&a.variant)
                    : a.kind == Kind::JsValue ? static_cast<void *>(&a.js)
                                              : a.value.data();
    }
    // Chamada direta na thread principal (o servidor também vive nela). `h` pode morrer
    // dentro da função; nada dele é usado depois.
    // Uma exceção JS que escapa da função vira um aviso da engine (QQmlEngine::warnings),
    // emitido durante a própria chamada: o "Error:"/"TypeError:" … vira ok:false.
    QList<QQmlError> thrown;
    QMetaObject::Connection watch;
    if (QQmlEngine *engine = qmlEngine(h)) {
        static const QRegularExpression errorRe(QStringLiteral("^\\w*Error\\b"));
        watch = connect(engine, &QQmlEngine::warnings, this, [&thrown](const QList<QQmlError> &warnings) {
            for (const QQmlError &e : warnings)
                if (errorRe.match(e.description()).hasMatch())
                    thrown << e;
        });
    }
    QMetaObject::metacall(h, QMetaObject::InvokeMetaMethod, method.methodIndex(), argv.data());
    if (watch)
        disconnect(watch);
    if (!thrown.isEmpty())
        return {false, QStringLiteral("%1 threw: %2").arg(fn, thrown.last().toString())};

    if (rt.id() == QMetaType::QVariant)
        return {true, resultText(retVariant)};
    if (rt == QMetaType::fromType<QJSValue>())
        return {true, resultText(retJs.toVariant())};
    return {true, resultText(ret)};
}

} // namespace v2::ipc
