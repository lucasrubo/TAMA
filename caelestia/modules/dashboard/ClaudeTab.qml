pragma ComponentBehavior: Bound

// Tamashi v2 (não existe no Caelestia): aba "Claude" do dashboard (vem do v1, qml/tabs/ClaudeTab.qml
// e ClaudeSessionList.qml). Limites do plano (5 h e semana, pela consulta do /usage), tokens de
// hoje, das últimas 5 h e dos 7 dias com o ano em quadradinhos (como o do GitHub), e a lista "Agora" das sessões do
// Claude Code com as tarefas em segundo plano. Ver caelestia/PATCHES.md.
import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Claude
import qs.components
import qs.components.controls
import qs.services
import qs.modules.claude

Item {
    id: root

    readonly property var sessions: ClaudeSessions.sessions.filter(s => !s.hidden)

    function resetsIn(ms: real): string {
        if (!ms)
            return "";
        const min = Math.max(0, Math.round((ms - Claude.now) / 60000));
        if (min < 60)
            return Tr.tr("resets in %1 min").arg(min);
        const h = Math.floor(min / 60);
        if (h < 24)
            return Tr.tr("resets in %1 h %2 min").arg(h).arg(min % 60);
        return Tr.tr("resets %1").arg(new Date(ms).toLocaleString(Qt.locale(), "ddd HH:mm"));
    }

    implicitWidth: 640
    implicitHeight: layout.implicitHeight

    Component.onCompleted: {
        Claude.tabsOpen++;
        ClaudeUsage.refresh();
        ClaudeSessions.refreshInstallState();
    }
    Component.onDestruction: Claude.tabsOpen--

    ColumnLayout {
        id: layout

        anchors.left: parent.left
        anchors.right: parent.right
        spacing: Tokens.spacing.medium

        // Cabeçalho
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.padding.large
            Layout.rightMargin: Tokens.padding.small
            spacing: Tokens.spacing.small

            ClaudeGlyph {
                size: 18
                status: Claude.status === "idle" ? "idle" : Claude.status
                spin: false
            }

            StyledText {
                Layout.fillWidth: true
                text: ClaudeUsage.plan ? Tr.tr("Claude · %1").arg(ClaudeUsage.plan.charAt(0).toUpperCase() + ClaudeUsage.plan.slice(1)) : Tr.tr("Claude")
                font: Tokens.font.body.builders.large.weight(Font.Medium).build()
            }

            IconButton {
                type: ButtonBase.Text
                icon: "refresh"
                disabled: ClaudeUsage.loading
                onClicked: ClaudeUsage.refresh()
            }
        }

        // Integração não instalada: o botão fica aqui também
        StyledRect {
            Layout.fillWidth: true
            visible: ClaudeSessions.installState !== ClaudeSessions.Installed
            implicitHeight: installRow.implicitHeight + Tokens.padding.large * 2
            radius: Tokens.rounding.large
            color: Qt.alpha(Claude.tint, 0.12)

            RowLayout {
                id: installRow

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Tokens.padding.large
                spacing: Tokens.spacing.medium

                MaterialIcon {
                    text: "link"
                    color: Claude.tint
                }

                StyledText {
                    Layout.fillWidth: true
                    text: ClaudeSessions.installState === ClaudeSessions.Outdated ? Tr.tr("The Claude Code integration is outdated. Update it to see sessions and answer Claude from the bar.") : Tr.tr("Install the Claude Code integration to see sessions and answer Claude from the bar.")
                    wrapMode: Text.WordWrap
                    font: Tokens.font.body.small
                }

                TextButton {
                    type: TextButton.Filled
                    text: ClaudeSessions.installState === ClaudeSessions.Outdated ? Tr.tr("Update") : Tr.tr("Install")
                    onClicked: ClaudeSessions.install()
                }
            }
        }

        // Limites do plano
        RowLayout {
            Layout.fillWidth: true
            visible: ClaudeUsage.limitsOn
            spacing: Tokens.spacing.medium

            LimitCard {
                Layout.fillWidth: true
                label: Tr.tr("5-hour session")
                value: ClaudeUsage.session
                resets: ClaudeUsage.sessionResetsAt
            }

            LimitCard {
                Layout.fillWidth: true
                label: Tr.tr("Week")
                value: ClaudeUsage.week
                resets: ClaudeUsage.weekResetsAt
            }
        }

        StyledText {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.padding.large
            visible: ClaudeUsage.limitsOn && (ClaudeUsage.limitsError !== "" || ClaudeUsage.limitsStale)
            text: ClaudeUsage.limitsStale ? Tr.tr("%1 · showing the limits from %2").arg(ClaudeUsage.limitsError).arg(new Date(ClaudeUsage.limitsAt).toLocaleString(Qt.locale(), "ddd HH:mm")) : ClaudeUsage.limitsError
            color: Colours.palette.m3error
            font: Tokens.font.body.small
            wrapMode: Text.WordWrap
        }

        // Tokens e o ano em quadradinhos
        StyledRect {
            Layout.fillWidth: true
            implicitHeight: usage.implicitHeight + Tokens.padding.large * 2
            radius: Tokens.rounding.large
            color: Colours.tPalette.m3surfaceContainer

            ColumnLayout {
                id: usage

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Tokens.padding.large
                spacing: Tokens.spacing.medium

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.spacing.large

                    Stat {
                        label: Tr.tr("Today")
                        value: Claude.tokens(ClaudeUsage.tokensToday)
                        sub: Tr.trN("%n response", "%n responses", ClaudeUsage.responsesToday)
                    }

                    Stat {
                        label: Tr.tr("Last 5 h")
                        value: Claude.tokens(ClaudeUsage.tokens5h)
                    }

                    Stat {
                        label: Tr.tr("7 days")
                        value: Claude.tokens(ClaudeUsage.tokens7d)
                        sub: Tr.trN("%n response", "%n responses", ClaudeUsage.responses7d)
                    }

                    Item {
                        Layout.fillWidth: true
                    }
                }

                // O ano em quadradinhos, como o gráfico de contribuições do GitHub: uma coluna por
                // semana (domingo em cima), a cor pelo uso do dia.
                Item {
                    id: heat

                    // O quadrado sai da largura: o ano ocupa o card até o fim
                    // (sempre 53 colunas: com o ano ainda carregando o layout não muda)
                    readonly property real cell: Math.max(6, Math.min(14, (width - days.width - Tokens.spacing.small - 52 * gap) / 53))
                    readonly property int gap: 2
                    readonly property int weeks: Math.ceil(ClaudeUsage.year.length / 7)
                    readonly property real maxDay: Math.max(1, ...ClaudeUsage.year.map(d => d.tokens))
                    property int hoveredIndex: -1
                    readonly property var hovered: hoveredIndex >= 0 ? ClaudeUsage.year[hoveredIndex] ?? null : null

                    // Um rótulo por mês, na semana em que ele começa (pelo domingo da coluna); um
                    // rótulo a menos de 3 colunas do seguinte sai pra não grudar.
                    readonly property var months: {
                        const out = [];
                        let last = -1;
                        for (let w = 0; w < weeks; w++) {
                            const first = ClaudeUsage.year[w * 7];
                            if (!first)
                                continue;
                            const d = new Date(first.day);
                            if (d.getMonth() === last)
                                continue;
                            last = d.getMonth();
                            if (out.length > 0 && w - out[out.length - 1].index < 3)
                                out.pop();
                            out.push({
                                index: w,
                                text: d.toLocaleDateString(Qt.locale(), "MMM")
                            });
                        }
                        return out;
                    }

                    function level(tokens: real): int {
                        if (tokens <= 0)
                            return 0;
                        // raiz: um dia gigante não apaga os outros
                        return Math.min(4, 1 + Math.floor(Math.sqrt(tokens / maxDay) * 4));
                    }

                    Layout.fillWidth: true
                    implicitHeight: monthRow.height + 7 * (cell + gap) + Tokens.spacing.small + hoverText.implicitHeight

                    // Meses em cima, na coluna onde cada um começa
                    Item {
                        id: monthRow

                        x: grid.x
                        width: grid.width
                        height: 16 + Tokens.spacing.small // os meses com um respiro antes dos quadrados

                        Repeater {
                            model: heat.months

                            StyledText {
                                required property var modelData

                                // o último (mês que acabou de começar) encosta na direita
                                x: Math.min(modelData.index * (heat.cell + heat.gap), monthRow.width - implicitWidth)
                                text: modelData.text
                                color: Colours.palette.m3onSurfaceVariant
                                font: Tokens.font.label.small
                            }
                        }
                    }

                    // Seg / Qua / Sex do lado, cada um centrado na sua linha
                    Item {
                        id: days

                        anchors.top: monthRow.bottom
                        anchors.left: parent.left
                        width: dayLabels.maxWidth
                        height: 7 * (heat.cell + heat.gap)

                        Repeater {
                            id: dayLabels

                            property real maxWidth: 0

                            model: [1, 3, 5]

                            StyledText {
                                required property int modelData

                                y: modelData * (heat.cell + heat.gap) + heat.cell / 2 - height / 2
                                text: Qt.locale().dayName(modelData, Locale.ShortFormat)
                                color: Colours.palette.m3onSurfaceVariant
                                font: Tokens.font.label.small
                                Component.onCompleted: dayLabels.maxWidth = Math.max(dayLabels.maxWidth, implicitWidth)
                            }
                        }
                    }

                    Grid {
                        id: grid

                        anchors.top: monthRow.bottom
                        anchors.left: days.right
                        anchors.leftMargin: Tokens.spacing.small
                        flow: Grid.TopToBottom
                        rows: 7
                        spacing: heat.gap

                        Repeater {
                            model: ClaudeUsage.year

                            Rectangle {
                                id: dayCell

                                required property var modelData
                                required property int index
                                readonly property int lvl: heat.level(modelData.tokens)

                                width: heat.cell
                                height: heat.cell
                                radius: 2
                                color: lvl === 0 ? Colours.layer(Colours.palette.m3surfaceContainerHighest, 2) : Qt.alpha(Claude.tint, [0, 0.3, 0.5, 0.75, 1][lvl])
                                border.width: heat.hoveredIndex === index ? 1.5 : 0
                                border.color: Colours.palette.m3onSurface

                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onEntered: heat.hoveredIndex = dayCell.index
                                    onExited: if (heat.hoveredIndex === dayCell.index)
                                        heat.hoveredIndex = -1
                                }
                            }
                        }
                    }

                    // O dia embaixo do mouse; sem mouse, o total do ano e a legenda
                    StyledText {
                        id: hoverText

                        anchors.top: grid.bottom
                        anchors.topMargin: Tokens.spacing.small
                        anchors.left: grid.left
                        text: heat.hovered ? Tr.tr("%1 · %2 tokens").arg(new Date(heat.hovered.day).toLocaleDateString(Qt.locale(), "ddd, d MMM yyyy")).arg(Claude.tokens(heat.hovered.tokens)) : ClaudeUsage.yearReady ? Tr.tr("%1 tokens in the last year").arg(Claude.tokens(ClaudeUsage.tokensYear)) : Tr.tr("Reading the last year…")
                        color: Colours.palette.m3onSurfaceVariant
                        font: Tokens.font.label.small
                    }

                    Row {
                        anchors.verticalCenter: hoverText.verticalCenter
                        anchors.right: grid.right
                        spacing: heat.gap

                        StyledText {
                            text: Tr.tr("Less")
                            color: Colours.palette.m3onSurfaceVariant
                            font: Tokens.font.label.small
                            rightPadding: Tokens.spacing.small
                        }

                        Repeater {
                            model: 5

                            Rectangle {
                                required property int index

                                anchors.verticalCenter: parent.verticalCenter
                                width: heat.cell
                                height: heat.cell
                                radius: 2
                                color: index === 0 ? Colours.layer(Colours.palette.m3surfaceContainerHighest, 2) : Qt.alpha(Claude.tint, [0, 0.3, 0.5, 0.75, 1][index])
                            }
                        }

                        StyledText {
                            text: Tr.tr("More")
                            color: Colours.palette.m3onSurfaceVariant
                            font: Tokens.font.label.small
                            leftPadding: Tokens.spacing.small
                        }
                    }
                }
            }
        }

        // Agora: as sessões
        StyledText {
            Layout.leftMargin: Tokens.padding.large
            visible: ClaudeConfig.values.listSessions !== false
            text: Tr.tr("Now")
            font: Tokens.font.body.builders.medium.weight(Font.Medium).build()
        }

        StyledRect {
            Layout.fillWidth: true
            visible: ClaudeConfig.values.listSessions !== false
            implicitHeight: list.implicitHeight + Tokens.padding.medium * 2
            radius: Tokens.rounding.large
            color: Colours.tPalette.m3surfaceContainer

            ColumnLayout {
                id: list

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Tokens.padding.medium
                spacing: Tokens.spacing.extraSmall

                Repeater {
                    model: root.sessions

                    SessionRow {
                        required property var modelData

                        Layout.fillWidth: true
                        session: modelData
                    }
                }

                StyledText {
                    Layout.margins: Tokens.padding.small
                    visible: root.sessions.length === 0
                    text: ClaudeSessions.installState === ClaudeSessions.Installed ? Tr.tr("No Claude Code session right now") : Tr.tr("Sessions show up here once the integration is installed")
                    color: Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.small
                }
            }
        }
    }

    component LimitCard: StyledRect {
        id: card

        required property string label
        required property real value
        required property real resets

        implicitHeight: cardRow.implicitHeight + Tokens.padding.large * 2
        radius: Tokens.rounding.large
        color: Colours.tPalette.m3surfaceContainer
        opacity: ClaudeUsage.limitsStale ? 0.6 : 1

        RowLayout {
            id: cardRow

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: Tokens.padding.large
            spacing: Tokens.spacing.large

            CircularProgress {
                implicitWidth: 56
                implicitHeight: 56
                value: card.value
                fgColour: card.value > 0.85 ? Colours.palette.m3error : Claude.tint
                bgColour: Qt.alpha(Claude.tint, 0.18)

                StyledText {
                    anchors.centerIn: parent
                    text: ClaudeUsage.hasLimits ? `${Math.round(card.value * 100)}%` : "–"
                    font: Tokens.font.label.medium
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                StyledText {
                    text: card.label
                    font: Tokens.font.body.builders.medium.weight(Font.Medium).build()
                }

                StyledText {
                    Layout.fillWidth: true
                    text: ClaudeUsage.hasLimits ? root.resetsIn(card.resets) : Tr.tr("Loading…")
                    color: Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.small
                    elide: Text.ElideRight
                }
            }
        }
    }

    component Stat: ColumnLayout {
        required property string label
        required property string value
        property string sub

        spacing: 0

        StyledText {
            text: parent.label
            color: Colours.palette.m3onSurfaceVariant
            font: Tokens.font.label.medium
        }

        StyledText {
            text: parent.value
            font: Tokens.font.title.medium
        }

        StyledText {
            visible: parent.sub !== ""
            text: parent.sub
            color: Colours.palette.m3onSurfaceVariant
            font: Tokens.font.label.small
        }
    }
}
