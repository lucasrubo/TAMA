#include "tilingmanager.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

bool near(const QRect &a, const QRect &b)
{
    return std::abs(a.x() - b.x()) <= 2 && std::abs(a.y() - b.y()) <= 2 && std::abs(a.width() - b.width()) <= 2
        && std::abs(a.height() - b.height()) <= 2;
}

// Posição da animação em t (0..1): ease-out cúbico 1-(1-t)^3 em x, y, largura e altura.
QRect lerp(const QRect &a, const QRect &b, double t)
{
    const double e = 1.0 - std::pow(1.0 - t, 3);
    auto mix = [e](int x, int y) { return qRound(x + (y - x) * e); };
    return QRect(mix(a.x(), b.x()), mix(a.y(), b.y()), mix(a.width(), b.width()), mix(a.height(), b.height()));
}

QString keyFor(const WindowInfo &w)
{
    return w.desktopId + QLatin1Char('|') + w.monitor;
}

} // namespace

TilingManager::TilingManager(std::shared_ptr<IWindowSystem> sys, TilingRulesData rules, QString opacityStatePath)
    : m_sys(std::move(sys)), m_rules(std::move(rules)), m_statePath(std::move(opacityStatePath))
{
    // Partida depois de um crash: o que o arquivo lista ficou translúcido. Volta a 255 só as
    // janelas que ainda são as mesmas (pid e classe); o setOpacity recusa as outras.
    if (m_statePath.isEmpty() || !QFile::exists(m_statePath))
        return;
    QFile f(m_statePath);
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
        f.close();
        for (const QJsonValue &v : arr) {
            const QJsonObject o = v.toObject();
            WindowInfo w;
            w.hwnd = quintptr(o.value(QLatin1String("hwnd")).toString().toULongLong(nullptr, 16));
            w.pid = quint32(o.value(QLatin1String("pid")).toInt());
            w.windowClass = o.value(QLatin1String("class")).toString();
            if (w.hwnd)
                m_sys->setOpacity(w, 255);
        }
    }
    QFile::remove(m_statePath);
}

// Marca o arquivo de estado como desatualizado; a gravação acontece no fim da varredura (ou
// no timer do dono, via scheduler), uma vez só, e nunca em cada transição.
void TilingManager::persistOpacity()
{
    if (m_statePath.isEmpty())
        return;
    m_stateDirty = true;
}

void TilingManager::requestStateWrite()
{
    if (!m_stateDirty)
        return;
    if (m_scheduler)
        m_scheduler();
    else
        flushOpacityState();
}

void TilingManager::setStateScheduler(std::function<void()> schedule)
{
    m_scheduler = std::move(schedule);
}

// Grava as janelas translúcidas (hwnd, pid, classe); nenhuma = remove o arquivo.
void TilingManager::flushOpacityState()
{
    if (m_statePath.isEmpty() || !m_stateDirty)
        return;
    m_stateDirty = false;
    QJsonArray arr;
    for (auto it = m_state.constBegin(); it != m_state.constEnd(); ++it) {
        if (it->alpha == 255 && !m_unrestored.contains(it.key()))
            continue;
        arr << QJsonObject{{QStringLiteral("hwnd"), QString::number(qulonglong(it.key()), 16)},
                           {QStringLiteral("pid"), int(it->info.pid)},
                           {QStringLiteral("class"), it->info.windowClass}};
    }
    ++m_stateWrites;
    if (arr.isEmpty()) {
        QFile::remove(m_statePath);
        return;
    }
    QDir().mkpath(QFileInfo(m_statePath).absolutePath());
    QFile f(m_statePath); // sem fsync: o arquivo só cobre crash do processo
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void TilingManager::setClock(std::function<qint64()> nowMs)
{
    m_clock = std::move(nowMs);
}

qint64 TilingManager::now() const
{
    if (m_clock)
        return m_clock();
    static QElapsedTimer t = [] { QElapsedTimer x; x.start(); return x; }();
    return t.elapsed();
}

// Um passo de cada animação: pede o retângulo interpolado; no fim pede exatamente o alvo.
void TilingManager::tick()
{
    if (m_inert)
        return;
    const qint64 t = now();
    for (auto it = m_anim.begin(); it != m_anim.end();) {
        const auto sit = m_state.find(it.key());
        if (sit == m_state.end() || !sit->inTree || sit->info.minimized || sit->info.shellHidden
            || (!m_cur.isEmpty() && sit->info.desktopId != m_cur)) {
            // Largou a animação no meio: se a janela ainda está visível, fixa no alvo uma vez.
            if (sit != m_state.end() && sit->inTree && !sit->info.minimized && !sit->info.shellHidden
                && it->to.isValid())
                m_sys->place(sit->info, it->to);
            it = m_anim.erase(it);
            continue;
        }
        Anim &a = it.value();
        const double p = m_animMs > 0 ? std::clamp(double(t - a.start) / m_animMs, 0.0, 1.0) : 1.0;
        const bool done = p >= 1.0;
        a.cur = done ? a.to : lerp(a.from, a.to, p);
        const bool ok = m_sys->place(sit->info, a.cur);
        if (done || !ok) {
            sit->tries = 0; // o "resiste" só vale contra o alvo final, na próxima varredura
            it = m_anim.erase(it);
        } else {
            ++it;
        }
    }
}

void TilingManager::setRules(TilingRulesData rules)
{
    m_rules = std::move(rules);
}

QRect TilingManager::usable(const QString &monitor)
{
    const QRect work = m_sys->workArea(monitor);
    return work.isValid() ? usableArea(work, kGapOut) : QRect();
}

bool TilingManager::eligible(const WindowInfo &w, const WState &st)
{
    if (w.minimized || st.refused || !m_rules.enabled || m_floating.contains(w.hwnd))
        return false;
    if (!shouldTile(w, m_rules, false))
        return false;
    return usable(w.monitor).isValid();
}

// Opacidade da janela encaixada: sem foco = inactiveOpacity (salvo regra `opaque`), com foco = 255.
// Só pede quando muda; grava o estado antes de pedir (cobre crash).
void TilingManager::applyOpacity(WState &st, quintptr hwnd)
{
    quint8 want = 255;
    if (hwnd != m_focused && m_rules.inactiveOpacity < 1.0) {
        bool keep = false;
        for (const TilingRule &r : std::as_const(m_rules.opaque))
            if (ruleMatches(r, st.info)) {
                keep = true;
                break;
            }
        if (!keep)
            want = quint8(qRound(m_rules.inactiveOpacity * 255));
    }
    if (want == st.alpha)
        return;
    const bool wasOpaque = st.alpha == 255;
    st.alpha = want;
    if (wasOpaque || want == 255)
        persistOpacity();
    m_sys->setOpacity(st.info, want);
}

// Volta a 255 (saiu do tiling ou fim da sessão).
void TilingManager::restoreOpacity(WState &st)
{
    if (st.alpha == 255)
        return;
    st.alpha = 255;
    persistOpacity();
    m_sys->setOpacity(st.info, 255);
}

void TilingManager::paint(WState &st, quintptr hwnd)
{
    applyOpacity(st, hwnd);
    const QRgb c = hwnd == m_focused ? m_active : m_inactive;
    if (st.painted && st.color == c)
        return;
    m_sys->setFrame(st.info, c);
    st.painted = true;
    st.frameClean = false;
    st.color = c;
}

// Tira a janela da árvore. Minimizada: mantém a borda (volta a ser inserida depois); senão
// devolve cantos e borda ao padrão do Windows.
void TilingManager::leaveTree(quintptr hwnd, WState &st)
{
    const auto it = m_trees.find(st.key);
    if (it != m_trees.end())
        it->tree.remove(hwnd);
    st.inTree = false;
    st.target = QRect();
    st.tries = 0;
    m_anim.remove(hwnd);
    restoreOpacity(st);
    if (st.painted && !st.info.minimized) {
        m_sys->resetFrame(st.info);
        st.painted = false;
        st.frameClean = true;
        st.color = 0;
    }
}

void TilingManager::setColors(QRgb active, QRgb inactive)
{
    m_active = active;
    m_inactive = inactive;
    if (m_inert)
        return;
    for (auto it = m_state.begin(); it != m_state.end(); ++it) {
        WState &st = it.value();
        if (st.inTree && st.painted && !st.info.minimized && (m_cur.isEmpty() || st.info.desktopId == m_cur))
            paint(st, it.key());
    }
    requestStateWrite();
}

QList<quintptr> TilingManager::apply(const QList<WindowInfo> &snap, const QString &currentDesktop, quintptr focused)
{
    if (m_inert)
        return {};
    m_snap = snap;
    // Minimizar já pedido e ainda não visto na varredura: trata como minimizada (sem place).
    const qint64 t = now();
    for (WindowInfo &w : m_snap) {
        const auto mi = m_minimizing.find(w.hwnd);
        if (mi == m_minimizing.end())
            continue;
        if (w.minimized || t >= mi.value())
            m_minimizing.erase(mi);
        else
            w.minimized = true;
    }
    m_cur = currentDesktop;
    m_focused = focused;
    return run();
}

QList<quintptr> TilingManager::run()
{
    QList<quintptr> toMinimize;

    // Janelas que sumiram da varredura.
    QSet<quintptr> present;
    for (const WindowInfo &w : std::as_const(m_snap))
        present.insert(w.hwnd);
    for (auto it = m_state.begin(); it != m_state.end();) {
        if (present.contains(it.key())) {
            ++it;
            continue;
        }
        if (it->inTree) {
            const auto t = m_trees.find(it->key);
            if (t != m_trees.end())
                t->tree.remove(it.key());
        }
        m_floating.remove(it.key());
        m_moving.remove(it.key());
        m_moveStart.remove(it.key());
        m_endPending.remove(it.key());
        m_keyGrace.remove(it.key());
        m_resizing.remove(it.key());
        m_anim.remove(it.key());
        m_minimizing.remove(it.key());
        const bool wasTranslucent = it->alpha != 255; // fechou: nunca manda trabalho a um HWND morto
        it = m_state.erase(it);
        if (wasTranslucent)
            persistOpacity();
    }

    // Atualiza o estado e tira da árvore quem deixou de ser candidata ou mudou de árvore.
    QSet<quintptr> wasTracked;
    for (const WindowInfo &w : std::as_const(m_snap)) {
        WState &st = m_state[w.hwnd];
        st.info = w;
        if (!st.inTree)
            continue;
        wasTracked.insert(w.hwnd);
        // Tela cheia (vídeo no navegador, jogo): continua na árvore com a vaga guardada e volta
        // para ela ao sair. Antes saía e voltava como janela nova, encaixada noutro lado.
        // O navegador tira barra de título e borda ao entrar em tela cheia (às vezes antes de
        // cobrir o monitor): essas mudanças também não tiram da árvore.
        WindowInfo probe = w;
        probe.fullscreen = false;
        probe.hasCaption = true;
        probe.resizable = true;
        probe.topmost = false;
        // Arrastando (ou recém-solta): o monitor da varredura muda no meio do caminho, mas a
        // janela segue na árvore dela até o soltar decidir. Antes ela pulava de árvore no meio
        // do arrasto e os tiles dos dois monitores se mexiam embaixo do cursor.
        const bool holdKey = m_moving.contains(w.hwnd) || m_endPending.contains(w.hwnd)
                             || m_keyGrace.value(w.hwnd, 0) > now();
        if (!eligible(probe, st) || (keyFor(w) != st.key && !holdKey))
            leaveTree(w.hwnd, st);
    }

    // Janelas novas, em ordem inversa da varredura (de baixo pra cima no z-order).
    bool firstNew = true;
    for (int i = int(m_snap.size()) - 1; i >= 0; --i) {
        const WindowInfo &w = m_snap.at(i);
        WState &st = m_state[w.hwnd];
        if (st.inTree || !eligible(w, st))
            continue;
        const QString key = keyFor(w);
        TreeEntry &e = m_trees[key];
        e.desktop = w.desktopId;
        e.monitor = w.monitor;
        // Divide a janela encaixada que tinha o foco: a nova costuma já ser a ativa quando é
        // varrida, então cai na última encaixada focada antes dela.
        quintptr at = 0;
        if (firstNew) {
            if (m_focused != w.hwnd && e.tree.contains(m_focused))
                at = m_focused;
            else if (m_lastTiledFocus != w.hwnd && e.tree.contains(m_lastTiledFocus))
                at = m_lastTiledFocus;
        }
        // Já maximizada ao entrar: tira do estado maximizado antes de encaixar (não é focusAlone).
        if (w.zoomed)
            m_sys->restore(w);
        e.tree.insert(w.hwnd, at, usable(w.monitor));
        st.key = key;
        st.inTree = true;
        st.target = QRect();
        st.tries = 0;
        firstNew = false;
    }

    // Fim de arrastar/redimensionar: o tamanho novo só chega nesta varredura. Mudou de tamanho =
    // redimensionou pela borda (o divisor segue a borda nova); senão foi arrastada (cursor no miolo de outro
    // tile = troca; na faixa de 25% da borda = divide aquele tile; fora = volta).
    for (auto pit = m_endPending.begin(); pit != m_endPending.end();) {
        const quintptr h = pit.key();
        const QPoint cur = pit.value();
        pit = m_endPending.erase(pit);
        const auto sit = m_state.find(h);
        if (sit == m_state.end() || !sit->inTree)
            continue;
        const QSize start = m_moveStart.take(h);
        const QSize now = sit->info.rect.size();
        const bool resized = start.isValid() && (std::abs(now.width() - start.width()) > 2
                                                 || std::abs(now.height() - start.height()) > 2);
        const auto t = m_trees.find(sit->key);
        if (resized && t != m_trees.end())
            t->tree.resizeLeaf(h, sit->info.rect, usable(sit->info.monitor), kGapIn);
        // Arrastada: o tile sob o cursor (em qualquer monitor da área virtual atual) decide;
        // faixa da borda divide o alvo naquele lado, miolo troca as duas, fora volta pra vaga.
        if (!resized && t != m_trees.end()) {
            // Com preview: vale o que estava na tela (o último plano mostrado).
            const auto plan = m_previewActive ? m_curPlan : planDrop(h, cur);
            static const char *const sides[] = {"esquerda", "direita", "cima", "baixo"};
            qInfo("[Tiling] soltou 0x%llx em %d,%d: %s", qulonglong(h), cur.x(), cur.y(),
                  !plan          ? "volta pra vaga"
                  : !plan->target ? qPrintable(QStringLiteral("vai pro monitor %1").arg(plan->monitor))
                  : plan->side ? qPrintable(QStringLiteral("divide 0x%1 (%2)")
                                                .arg(qulonglong(plan->target), 0, 16)
                                                .arg(QLatin1String(sides[int(*plan->side)])))
                               : qPrintable(QStringLiteral("troca com 0x%1").arg(qulonglong(plan->target), 0, 16)));
            if (plan)
                applyDrop(h, *plan);
        }
        clearDrag(); // o layout real já é o do preview
        m_keyGrace.insert(h, this->now() + kDropGraceMs); // `now` aqui é o tamanho
        sit->target = QRect(); // força o novo pedido: volta ao tile
        sit->tries = 0;
    }

    // Maximizada pela barra de título: restaura e devolve as outras da árvore.
    for (const WindowInfo &w : std::as_const(m_snap)) {
        const WState &st = m_state.value(w.hwnd);
        if (st.inTree && wasTracked.contains(w.hwnd) && st.seen && !st.zoomed && w.zoomed
            && (m_cur.isEmpty() || w.desktopId == m_cur)) {
            m_sys->restore(w);
            for (quintptr o : focusAlone(w.hwnd))
                if (!toMinimize.contains(o))
                    toMinimize << o;
        }
    }

    // Redimensionando agora (pela borda, ainda segurando): o divisor acompanha a cada varredura e
    // as vizinhas se ajustam na hora, sem animação (a janela segurada fica com o usuário).
    bool liveResize = false;
    for (quintptr h : std::as_const(m_moving)) {
        const auto sit = m_state.find(h);
        if (sit == m_state.end() || !sit->inTree || !m_moveStart.contains(h))
            continue;
        const QSize start = m_moveStart.value(h);
        const QSize now = sit->info.rect.size();
        if (std::abs(now.width() - start.width()) <= 2 && std::abs(now.height() - start.height()) <= 2)
            continue; // arrastando (ou parada): nada a fazer
        const auto t = m_trees.find(sit->key);
        if (t != m_trees.end() && t->tree.resizeLeaf(h, sit->info.rect, usable(sit->info.monitor), kGapIn))
            liveResize = true;
    }

    // Ninguém mais sendo arrastado (fechou no meio, ou o soltar já foi decidido): sem preview.
    if (m_moving.isEmpty() && m_endPending.isEmpty())
        clearDrag();

    // Layout das árvores da área atual. Arrastando: as árvores do preview (as outras janelas já
    // abrem espaço onde a arrastada vai cair).
    for (auto it = m_trees.begin(); it != m_trees.end(); ++it) {
        TreeEntry &e = it.value();
        if (!m_cur.isEmpty() && e.desktop != m_cur)
            continue;
        const QRect area = usable(e.monitor);
        if (!area.isValid())
            continue;
        const auto pv = m_previewTrees.find(it.key());
        DwindleTree *shown = pv != m_previewTrees.end() ? &pv.value() : &e.tree;
        bool again = true;
        while (again) {
            again = false;
            const QHash<quintptr, QRect> lay = shown->layout(area, kGapIn);
            for (quintptr h : shown->leaves()) {
                WState &st = m_state[h];
                const QRect target = lay.value(h);
                if (!target.isValid())
                    continue;
                // Escondida pelo Tamashi (área de trabalho própria, ou ainda na carência do show):
                // nada de place/pintura, e nunca conta como recusa.
                if (st.info.shellHidden) {
                    m_anim.remove(h);
                    continue;
                }
                // Em tela cheia (ou entrando/saindo: sem barra/borda): a vaga fica reservada, mas nada de place, borda ou transparência.
                // Ao sair, o alvo é o mesmo e a janela volta (tries zerado para o place sair).
                if (st.info.fullscreen || !st.info.hasCaption || !st.info.resizable || st.info.topmost) {
                    m_anim.remove(h);
                    restoreOpacity(st);
                    st.tries = 0;
                    continue;
                }
                if (m_moving.contains(h)) {
                    m_anim.remove(h);
                } else {
                    bool doPlace = false;
                    QRect asked = target;
                    if (target != st.target) {
                        // Janela que já estava na tela desliza (da posição atual da animação, se houver);
                        // janela nova vai direto.
                        const bool animated = m_anim.contains(h);
                        if (m_animMs > 0 && !liveResize && st.seen && st.info.rect.isValid()
                            && (animated || !near(st.info.rect, target))) {
                            Anim a;
                            a.from = animated ? m_anim.value(h).cur : st.info.rect;
                            a.to = target;
                            a.cur = a.from;
                            a.start = now();
                            m_anim.insert(h, a);
                            asked = a.from;
                        } else {
                            m_anim.remove(h);
                        }
                        st.target = target;
                        st.tries = 0;
                        doPlace = true;
                    } else if (m_anim.contains(h)) {
                        // Animando: o eco da varredura não gera place nem conta como resistência.
                    } else if (!near(st.info.rect, target) && st.tries < kMaxPlaceTries) {
                        ++st.tries;
                        doPlace = true;
                    }
                    if (doPlace && !m_sys->place(st.info, asked)) {
                        m_anim.remove(h);
                        qWarning("[Tiling] janela 0x%llx recusou o reposicionamento; fica solta nesta sessão",
                                 qulonglong(h));
                        st.refused = true;
                        e.tree.remove(h);
                        if (shown != &e.tree)
                            shown->remove(h);
                        st.inTree = false;
                        st.target = QRect();
                        restoreOpacity(st);
                        m_sys->resetFrame(st.info);
                        st.painted = false;
                        st.color = 0;
                        again = true;
                        break;
                    }
                }
                paint(st, h);
            }
        }
    }

    for (const WindowInfo &w : std::as_const(m_snap)) {
        WState &st = m_state[w.hwnd];
        // Jogo ou tela cheia: sem borda nossa (o DWM a desenha por cima do conteúdo, uma linha
        // clara em volta). Vale também para a que um TAMA anterior deixou ao morrer sem limpar.
        if ((w.game || w.fullscreen) && !w.minimized && !w.shellHidden && !st.frameClean) {
            m_sys->resetFrame(w);
            st.frameClean = true;
            st.painted = false;
            st.color = 0;
        }
        st.zoomed = w.zoomed;
        st.seen = true;
    }
    if (m_focused && isTiled(m_focused))
        m_lastTiledFocus = m_focused;
    for (quintptr o : std::as_const(toMinimize))
        noteMinimizing(o); // quem vai ser minimizado não anima nem recebe place daqui pra frente
    requestStateWrite();
    return toMinimize;
}

bool TilingManager::toggleFloating(quintptr hwnd)
{
    const bool nowFloating = !m_floating.contains(hwnd);
    if (nowFloating)
        m_floating.insert(hwnd);
    else
        m_floating.remove(hwnd);
    if (!m_inert && !m_snap.isEmpty())
        run();
    return nowFloating;
}

bool TilingManager::isTiled(quintptr hwnd) const
{
    const auto it = m_state.constFind(hwnd);
    return it != m_state.constEnd() && it->inTree;
}

QList<quintptr> TilingManager::focusAlone(quintptr hwnd)
{
    QList<quintptr> out;
    const auto it = m_state.constFind(hwnd);
    if (it == m_state.constEnd() || !it->inTree)
        return out;
    const auto t = m_trees.constFind(it->key);
    if (t == m_trees.constEnd())
        return out;
    for (quintptr h : t->tree.leaves())
        if (h != hwnd)
            out << h;
    return out;
}

QList<quintptr> TilingManager::tiledOn(const QString &desktopId, const QString &monitor) const
{
    const auto t = m_trees.constFind(desktopId + QLatin1Char('|') + monitor);
    return t == m_trees.constEnd() ? QList<quintptr>() : t->tree.leaves();
}

void TilingManager::noteMinimizing(quintptr hwnd)
{
    if (m_inert)
        return;
    m_minimizing.insert(hwnd, now() + 1000);
    m_anim.remove(hwnd);
    const auto it = m_state.find(hwnd);
    if (it != m_state.end())
        it->info.minimized = true;
}

void TilingManager::moveSizeStarted(quintptr hwnd)
{
    if (m_inert || !isTiled(hwnd))
        return;
    m_moving.insert(hwnd);
    // Tamanho real da janela agora: no meio de uma animação é o último retângulo pedido; senão o
    // do tile (o último pedido); a varredura pode estar atrasada em relação aos dois. Sem alvo,
    // o da varredura. Arrastar (mesmo tamanho) nunca vira redimensionar.
    const auto an = m_anim.constFind(hwnd);
    const WState st = m_state.value(hwnd);
    const QSize start = an != m_anim.constEnd() ? an->cur.size()
        : st.target.isValid()                   ? st.target.size()
                                                : st.info.rect.size();
    m_anim.remove(hwnd);
    m_moveStart.insert(hwnd, start);
    m_endPending.remove(hwnd);
    // Cursor na borda da janela ao agarrar = redimensionar (o preview não aparece). A barra de
    // título fica a mais de kEdge px da borda de cima.
    constexpr int kEdge = 8;
    const QRect at = an != m_anim.constEnd() ? an->cur : st.target.isValid() ? st.target : st.info.rect;
    const QPoint c = m_sys->cursorPos();
    const bool onEdge = at.isValid() && at.contains(c)
        && (c.x() - at.left() < kEdge || at.right() - c.x() < kEdge || c.y() - at.top() < kEdge
            || at.bottom() - c.y() < kEdge);
    if (onEdge)
        m_resizing.insert(hwnd);
    else
        m_resizing.remove(hwnd);
    // O mapa das zonas: os tiles da área virtual atual como estão agora.
    clearDrag();
    qInfo("[Tiling] agarrou 0x%llx (%s) cursor %d,%d%s", qulonglong(hwnd), qPrintable(st.info.cls), c.x(), c.y(),
          onEdge ? " [borda: redimensionar]" : "");
    for (auto t = m_trees.constBegin(); t != m_trees.constEnd(); ++t) {
        if (!m_cur.isEmpty() && t->desktop != m_cur)
            continue;
        for (quintptr o : t->tree.leaves()) {
            const WState &os = m_state.value(o);
            const QRect r = os.target;
            qInfo("[Tiling]   tile 0x%llx %s \"%s\" alvo %d,%d %dx%d real %d,%d %dx%d%s%s", qulonglong(o),
                  qPrintable(os.info.cls), qPrintable(os.info.title.left(40)), r.x(), r.y(), r.width(), r.height(),
                  os.info.rect.x(), os.info.rect.y(), os.info.rect.width(), os.info.rect.height(),
                  os.info.minimized ? " [min]" : "", os.info.shellHidden ? " [oculta]" : "");
        }
    }
}

void TilingManager::clearDrag()
{
    m_curPlan.reset();
    m_previewActive = false;
    m_previewTrees.clear();
    m_previewPlan.clear();
}

// O tile sob o cursor, onde ele está na tela agora (durante o arrasto, o alvo do preview:
// as outras janelas já abriram espaço). Fora de qualquer tile = nenhum.
std::optional<TilingManager::DropPlan> TilingManager::planDrop(quintptr hwnd, QPoint cursor) const
{
    const auto sit = m_state.constFind(hwnd);
    if (sit == m_state.constEnd() || !sit->inTree)
        return std::nullopt;
    for (auto t = m_trees.constBegin(); t != m_trees.constEnd(); ++t) {
        if (!m_cur.isEmpty() && t->desktop != m_cur)
            continue;
        for (quintptr o : t->tree.leaves()) {
            if (o == hwnd)
                continue;
            const QRect tile = m_state.value(o).target;
            if (tile.isValid() && tile.contains(cursor))
                return DropPlan{t.key(), o, dropZone(tile, cursor), t->desktop, t->monitor};
        }
    }
    // Fora de qualquer tile, mas noutro monitor (vazio, ou no vão entre os tiles dele): entra na
    // árvore daquele monitor. No próprio monitor, fora de tile = volta pra vaga.
    const QString mon = m_sys->monitorAt(cursor);
    const auto from = m_trees.constFind(sit->key);
    if (mon.isEmpty() || from == m_trees.constEnd() || mon == from->monitor || !m_sys->workArea(mon).isValid())
        return std::nullopt;
    const QString desk = m_cur.isEmpty() ? from->desktop : m_cur;
    return DropPlan{desk + QLatin1Char('|') + mon, 0, std::nullopt, desk, mon};
}

// As árvores como ficam depois do soltar (só as que mudam). O preview ao vivo e o soltar usam
// esta mesma conta, então o que aparece durante o arrasto é o que fica.
QHash<QString, DwindleTree> TilingManager::simulateDrop(quintptr hwnd, const DropPlan &plan)
{
    QHash<QString, DwindleTree> out;
    const QString fromKey = m_state.value(hwnd).key;
    const auto from = m_trees.constFind(fromKey);
    const auto to = m_trees.constFind(plan.key);
    if (from == m_trees.constEnd())
        return out;
    if (!plan.target) {
        // Entra noutro monitor fora de qualquer tile: divide a última dele (ou vira a raiz).
        if (fromKey == plan.key)
            return out;
        const QRect area = usable(plan.monitor);
        if (!area.isValid())
            return out;
        DwindleTree src = from->tree;
        src.remove(hwnd);
        DwindleTree dst = to != m_trees.constEnd() ? to->tree : DwindleTree();
        dst.insert(hwnd, 0, area);
        out.insert(fromKey, src);
        out.insert(plan.key, dst);
        return out;
    }
    if (to == m_trees.constEnd())
        return out;
    if (plan.side) {
        DwindleTree src = from->tree;
        src.remove(hwnd);
        DwindleTree dst = fromKey == plan.key ? src : to->tree;
        if (!dst.insertBeside(hwnd, plan.target, *plan.side))
            dst.insert(hwnd, plan.target, usable(to->monitor));
        if (fromKey != plan.key)
            out.insert(fromKey, src);
        out.insert(plan.key, dst);
    } else if (fromKey == plan.key) {
        DwindleTree t = from->tree;
        t.swap(hwnd, plan.target);
        out.insert(fromKey, t);
    } else {
        // Troca entre monitores: cada uma fica na vaga da outra.
        DwindleTree src = from->tree;
        DwindleTree dst = to->tree;
        src.replace(hwnd, plan.target);
        dst.replace(plan.target, hwnd);
        out.insert(fromKey, src);
        out.insert(plan.key, dst);
    }
    return out;
}

void TilingManager::applyDrop(quintptr hwnd, const DropPlan &plan)
{
    const QHash<QString, DwindleTree> sim = simulateDrop(hwnd, plan);
    if (sim.isEmpty())
        return;
    WState &st = m_state[hwnd];
    const QString fromKey = st.key;
    for (auto it = sim.constBegin(); it != sim.constEnd(); ++it) {
        TreeEntry &e = m_trees[it.key()];
        if (e.monitor.isEmpty() && it.key() == plan.key) { // árvore nova (monitor que estava vazio)
            e.desktop = plan.desktop;
            e.monitor = plan.monitor;
        }
        e.tree = it.value();
    }
    if (fromKey != plan.key) {
        st.key = plan.key;
        if (!plan.side && plan.target) {
            WState &other = m_state[plan.target];
            other.key = fromKey;
            other.tries = 0;
            m_keyGrace.insert(plan.target, now() + kDropGraceMs);
        }
    }
}

bool TilingManager::moveDirection(quintptr hwnd, DropSide dir)
{
    if (m_inert || !m_moving.isEmpty())
        return false;
    const auto sit = m_state.constFind(hwnd);
    if (sit == m_state.constEnd() || !sit->inTree || !sit->target.isValid())
        return false;
    const QRect me = sit->target;
    // Distância até o tile naquele lado (< 0 = não está daquele lado) e sobreposição no outro eixo.
    const auto measure = [&](const QRect &r, int &dist, int &overlap) {
        switch (dir) {
        case DropSide::Left:
            dist = me.left() - r.right();
            overlap = std::min(me.bottom(), r.bottom()) - std::max(me.top(), r.top());
            break;
        case DropSide::Right:
            dist = r.left() - me.right();
            overlap = std::min(me.bottom(), r.bottom()) - std::max(me.top(), r.top());
            break;
        case DropSide::Top:
            dist = me.top() - r.bottom();
            overlap = std::min(me.right(), r.right()) - std::max(me.left(), r.left());
            break;
        case DropSide::Bottom:
            dist = r.top() - me.bottom();
            overlap = std::min(me.right(), r.right()) - std::max(me.left(), r.left());
            break;
        }
    };
    // A vizinha mais adequada daquele lado: no próprio monitor (sameTree) ou nos outros.
    const auto findBest = [&](bool sameTree) {
    std::optional<DropPlan> best;
    int bestDist = 0, bestOverlap = 0;
    for (auto t = m_trees.constBegin(); t != m_trees.constEnd(); ++t) {
        if (!m_cur.isEmpty() && t->desktop != m_cur)
            continue;
        if ((t.key() == sit->key) != sameTree)
            continue;
        for (quintptr o : t->tree.leaves()) {
            const QRect r = m_state.value(o).target;
            if (o == hwnd || !r.isValid())
                continue;
            int dist = 0, overlap = 0;
            measure(r, dist, overlap);
            if (dist < 0)
                continue; // não está daquele lado
            // Sobrepondo no outro eixo vence; depois o mais perto; depois a maior sobreposição.
            bool better = true;
            if (best) {
                if ((overlap > 0) != (bestOverlap > 0))
                    better = overlap > 0;
                else if (dist != bestDist)
                    better = dist < bestDist;
                else
                    better = overlap > bestOverlap;
            }
            if (better) {
                // No mesmo monitor troca; noutro entra pelo lado de frente (dividindo o tile).
                static const DropSide facing[] = {DropSide::Right, DropSide::Left, DropSide::Bottom, DropSide::Top};
                best = DropPlan{t.key(), o, sameTree ? std::nullopt : std::optional<DropSide>(facing[int(dir)])};
                bestDist = dist;
                bestOverlap = overlap;
            }
        }
    }
    return best;
    };

    const auto finish = [&] {
        m_keyGrace.insert(hwnd, now() + kDropGraceMs);
        m_state[hwnd].tries = 0;
        run();
        return true;
    };

    // 1) Vizinha no próprio monitor: troca.
    if (const auto best = findBest(true)) {
        applyDrop(hwnd, *best);
        return finish();
    }
    // 2) Encostada na borda sem ocupá-la inteira (ex.: embaixo à esquerda, Win+←): vira a
    //    coluna/linha inteira daquele lado e o resto vai pro outro. Já ocupa a borda: passo 3.
    const auto t = m_trees.find(sit->key);
    if (t != m_trees.end()) {
        const QRect area = usable(t->monitor);
        DwindleTree sim = t->tree;
        sim.remove(hwnd);
        if (sim.size() > 0 && sim.insertAtEdge(hwnd, dir) && sim.layout(area, kGapIn).value(hwnd) != me) {
            t->tree = sim;
            return finish();
        }
    }
    // 3) Outro monitor daquele lado: entra pelo lado de frente.
    if (const auto best = findBest(false)) {
        applyDrop(hwnd, *best);
        return finish();
    }
    return false;
}

// Arrasto: as outras janelas vão para o layout simulado (deslizam ao vivo) e devolve onde a
// arrastada vai ficar. Inválido = nada sendo arrastado (ou redimensionando).
QRect TilingManager::dropPreview(QPoint cursor)
{
    if (m_inert)
        return {};
    for (quintptr h : std::as_const(m_moving)) {
        const auto sit = m_state.constFind(h);
        if (sit == m_state.constEnd() || !sit->inTree || !m_moveStart.contains(h) || m_resizing.contains(h))
            continue;
        const QSize start = m_moveStart.value(h);
        const QSize size = sit->info.rect.size();
        if (std::abs(size.width() - start.width()) > 2 || std::abs(size.height() - start.height()) > 2)
            continue; // redimensionando pela borda
        // Onde a arrastada fica com o plano atual: no layout simulado (ou na vaga dela).
        const auto slotFor = [&](const std::optional<DropPlan> &p) -> QRect {
            const QString key = p ? p->key : sit->key;
            const auto t = m_trees.constFind(key);
            const auto pt = m_previewTrees.constFind(key);
            // Monitor vazio: a árvore só existe no preview.
            if (t == m_trees.constEnd() && (pt == m_previewTrees.constEnd() || !p))
                return {};
            const DwindleTree &tree = pt != m_previewTrees.constEnd() ? pt.value() : t->tree;
            return tree.layout(usable(t != m_trees.constEnd() ? t->monitor : p->monitor), kGapIn).value(h);
        };
        // Cursor no espaço que já abriu pra ela: o plano fica (as outras saíram dali; reler as
        // zonas agora faria o destino ir e voltar). Senão: o tile sob o cursor, onde está na tela.
        const QRect slot = slotFor(m_curPlan);
        const std::optional<DropPlan> plan = m_previewActive && slot.contains(cursor) ? m_curPlan : planDrop(h, cursor);
        m_previewActive = true;
        m_curPlan = plan;
        const QString planId = plan ? QStringLiteral("%1|%2|%3").arg(plan->key).arg(plan->target).arg(plan->side ? int(*plan->side) : -1)
                                    : QString();
        if (planId != m_previewPlan) {
            m_previewPlan = planId;
            m_previewTrees = plan ? simulateDrop(h, *plan) : QHash<QString, DwindleTree>{};
            run(); // as outras deslizam já para o layout novo (a arrastada fica com o usuário)
            qInfo("[Tiling] preview cursor %d,%d: %s", cursor.x(), cursor.y(),
                  plan ? qPrintable(QStringLiteral("alvo 0x%1 lado %2").arg(qulonglong(plan->target), 0, 16).arg(plan->side ? int(*plan->side) : -1))
                       : "vaga original");
        }
        return slotFor(plan);
    }
    return {};
}

// Só marca o fim; a decisão (arrastou ou redimensionou) fica para a próxima apply(), que já
// traz o retângulo final. O HyprBackend pede essa varredura logo depois.
void TilingManager::moveSizeEnded(quintptr hwnd)
{
    if (m_inert || !m_moving.remove(hwnd))
        return;
    m_resizing.remove(hwnd);
    m_endPending.insert(hwnd, m_sys->cursorPos());
}

void TilingManager::releaseAll()
{
    if (m_inert)
        return;
    for (auto it = m_state.begin(); it != m_state.end(); ++it) {
        if (it->painted)
            m_sys->resetFrame(it->info);
        if (it->alpha != 255) {
            it->alpha = 255;
            m_sys->setOpacity(it->info, 255);
        }
    }
    // Espera a fila de opacidade: quem não voltou a 255 (janela travada) continua no arquivo,
    // para a próxima partida tentar de novo.
    for (quintptr h : m_sys->settleOpacity())
        if (m_state.contains(h))
            m_unrestored.insert(h);
    persistOpacity(); // tudo a 255: apaga o arquivo (se nada ficou pendente)
    flushOpacityState();
    m_state.clear();
    m_trees.clear();
    m_moving.clear();
    m_moveStart.clear();
    m_endPending.clear();
    m_keyGrace.clear();
    m_resizing.clear();
    clearDrag();
    m_anim.clear();
    m_minimizing.clear();
    m_inert = true;
}
