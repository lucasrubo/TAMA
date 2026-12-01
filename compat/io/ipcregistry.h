#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class IpcHandler;

namespace v2::ipc {

// Uma função chamável de um alvo: nome, tipos C++ dos parâmetros como o meta-objeto do
// QML os informa (QString, int, bool, double, QVariant), tipo de retorno ("void" quando
// não devolve nada) e nomes dos parâmetros.
struct FunctionInfo {
    QString name;
    QStringList paramTypes;
    QString returnType;
    QStringList paramNames;
};

// Registro dos IpcHandler vivos (só thread principal). As funções de um alvo são os
// métodos do meta-objeto dele além dos do IpcHandler/QObject (as `function` do QML, ou
// Q_INVOKABLE de uma subclasse C++); sinais nunca são chamáveis.
//
// Alvos repetidos: vale o PRIMEIRO handler registrado (ordem de criação) que estiver com
// enabled e esse target; os seguintes são ignorados (um aviso por handler/target) até o
// primeiro sumir, ser desligado ou trocar de target. enabled:false ou target vazio: fora
// de targets() e das chamadas. Handler destruído: sai do registro (QPointer de reserva).
//
// Tipos de parâmetro aceitos (texto do pedido -> tipo): string (QString, como veio),
// int (inteiro decimal de 32 bits), bool (true/false/1/0), real (double finito: nan/inf
// recusados), var e sem
// tipo (QVariant/QJSValue com o texto). Outros (url, list<…>, objetos) dão erro claro
// sem chamar a função. O retorno vira texto: void = "", bool = true/false, números no
// formato mais curto, listas/objetos em JSON. Uma exceção JS que escapa da função (aviso
// "…Error: …" da QQmlEngine durante a chamada) vira ok:false com o texto do erro; um
// `throw` de valor que não seja Error (ex.: throw "x") não é reconhecido.
class IpcRegistry : public QObject
{
    Q_OBJECT

public:
    static IpcRegistry *instance();

    void add(IpcHandler *h);
    void remove(IpcHandler *h);
    void update(IpcHandler *h); // target/enabled mudou

    QStringList targets() const; // ordenados, sem repetição
    QList<FunctionInfo> functions(const QString &target) const;

    struct Result {
        bool ok = false;
        QString text; // valor devolvido ou mensagem de erro
    };
    Result call(const QString &target, const QString &function, const QStringList &args);

    // Texto do `--ipc show`: "target <alvo>" e "  function <nome>(<p>: <tipo>, …): <ret>".
    QString describe() const;

    // Nome QML de um tipo C++ do meta-objeto (QString -> string, double -> real, ...).
    static QString qmlTypeName(const QString &cppType);

private:
    IpcRegistry() = default;
    IpcHandler *active(const QString &target) const;
    void checkDuplicate(IpcHandler *h);

    QList<QPointer<IpcHandler>> m_handlers;
    QHash<IpcHandler *, QString> m_warned; // handler -> target já avisado como repetido
};

} // namespace v2::ipc
