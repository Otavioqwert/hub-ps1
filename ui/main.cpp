#include "controller.hpp"
#include "cover_flow.hpp"

#include <QApplication>
#include <QDir>
#include <QDesktopServices>
#include <QInputDialog>
#include <QListWidget>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QUrl>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr auto style = R"CSS(
    QWidget#sky { color: #f5efff; }
    QLabel, QTabBar, QStackedWidget { color: #f5efff; background: transparent; }
    QTabBar::tab { background: transparent; color: #b8afd1; padding: 12px 25px; }
    QTabBar::tab:selected { color: #faf5ff; background: rgba(129, 95, 184, 65);
                            border-radius: 11px; }
    QWidget#navigation, QWidget#panel { border: 1px solid rgba(192, 160, 255, 76);
                        background: rgba(34, 28, 57, 163); border-radius: 17px; }
    QLineEdit { color: #f5efff; background: rgba(34, 28, 57, 190);
                border: 1px solid #7961a3; border-radius: 12px; padding: 9px 14px; }
    QLabel#title { font-size: 33px; font-weight: 700; }
    QLabel#badge { color: #d6c5fa; padding: 5px 13px; border-radius: 12px;
                   border: 1px solid rgba(199, 168, 255, 77);
                   background: rgba(100, 64, 145, 65); }
    QPushButton { color: #eee3ff; background: rgba(90, 58, 132, 119);
                  border: 1px solid #7961a3; border-radius: 12px; padding: 9px 19px; }
    QPushButton#play { color: #211232; font-size: 16px; font-weight: 700;
                       border: 1px solid #e6cfff; padding: 11px 48px;
                       background: qlineargradient(x1:0, y1:0, x2:1, y2:1,
                                   stop:0 #e0c8ff, stop:1 #aa85f8); }
    QPushButton:hover, QPushButton#play:hover { background: #e4ccff; color: #211232; }
    QPushButton:focus { border: 2px solid #fff; }
    QPushButton#play:disabled, QPushButton:disabled {
        color: #c3b3d8; background: #38294b; border: 1px solid #65527c; }
)CSS";

QLabel* plainLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setAlignment(Qt::AlignCenter);
    return label;
}

class Library final : public Sky {
public:
    Library() {
        setObjectName("sky");
        setWindowTitle(tr("Hub PS1"));
        setMinimumSize(420, 485);
        resize(1180, 760);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 22, 20, 24);
        layout->setSpacing(17);
        auto* navigation = new QWidget(this);
        navigation->setObjectName("navigation");
        auto* barLayout = new QHBoxLayout(navigation);
        barLayout->setContentsMargins(5, 5, 5, 5);
        auto* tabs = new QTabBar(navigation);
        tabs->setAccessibleName(tr("Seções da Hub"));
        tabs->setDrawBase(false);
        tabs->setExpanding(false);
        tabs->addTab(tr("Biblioteca"));
        tabs->addTab(tr("Sessão Cache"));
        tabs->addTab(tr("Ajustes"));
        barLayout->addWidget(tabs);
        layout->addWidget(navigation, 0, Qt::AlignHCenter);

        pages = new QStackedWidget(this);
        layout->addWidget(pages, 1);
        makeLibrary();
        makeSession();
        makeSettings();

        connect(tabs, &QTabBar::currentChanged, this, [this](int index) {
            pages->setCurrentIndex(index);
            if (index == 0) flow->setFocus();
        });
        flow->changed = [this] { showSelected(); };
        flow->activated = [this] { play(); };

        connect(&worker, &QProcess::started, this, [this] {
            worker.write(request);
            worker.closeWriteChannel();
        });
        connect(&worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                complete(tr("Não foi possível iniciar o Python. %1").arg(worker.errorString()));
            }
        });
        connect(&worker, &QProcess::readyReadStandardError, this, [this] {
            progressBuffer += worker.readAllStandardError();
            while (progressBuffer.contains('\n')) {
                const auto line = progressBuffer.left(progressBuffer.indexOf('\n'));
                progressBuffer.remove(0, line.size() + 1);
                const auto object = QJsonDocument::fromJson(line).object();
                if (object.contains("progress"))
                    activity->setText(tr("Instalando… %1%").arg(object.value("progress").toInt()));
                else diagnosticsBuffer += line + '\n';
            }
        });
        connect(&worker, &QProcess::finished, this, &Library::receive);
        connect(&player, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                activeTitle.clear();
                refreshSession();
                notify(tr("Não foi possível iniciar o emulador. %1").arg(player.errorString()));
            }
        });
        connect(&player, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            activeTitle.clear();
            refreshSession();
            if (status != QProcess::NormalExit || code != 0)
                notify(tr("O emulador encerrou com código %1.").arg(code));
        });

        connect(&poll, &QTimer::timeout, this, [this] {
            const auto pressed = controller.pressed();
            if (!isActiveWindow() || pages->currentIndex() != 0) return;
            if (pressed & Controller::Left) flow->step(-1);
            if (pressed & Controller::Right) flow->step(1);
            if (pressed & Controller::Confirm) play();
        });
        poll.start(30);
        flow->setFocus();
        refreshSession();
    }

    ~Library() override {
        worker.disconnect(this);
        player.disconnect(this);
        // O processo do emulador pertence à sessão da Hub.
        for (auto* process : {&worker, &player}) {
            if (process->state() == QProcess::NotRunning) continue;
            process->kill();
            process->waitForFinished();
        }
    }

    void load(const QStringList& paths) {
        requestWorker({{"paths", QJsonArray::fromStringList(paths)}}, false);
    }

    void preview() {
        if (pending) return;
        allGames = {
            {-1, tr("Cidade Neon"), "CUE", {}, 0, true, true},
            {-2, tr("Circuito Aurora"), "ISO", {}, 0, true, true},
            {-3, tr("Expedição Boreal"), "PBP", {}, 0, true, true},
            {-4, tr("Projeto Nébula"), "CHD", {}, 0, true, true}
        };
        filterGames();
    }

private:
    void makeLibrary() {
        auto* page = new QWidget(pages);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);
        auto* actions = new QHBoxLayout;
        searchInput = new QLineEdit(page);
        searchInput->setPlaceholderText(tr("Buscar na biblioteca"));
        searchInput->setClearButtonEnabled(true);
        auto* archive = new QPushButton(tr("Buscar online"), page);
        auto* add = new QPushButton(tr("Adicionar"), page);
        actions->addWidget(searchInput, 1);
        actions->addWidget(archive);
        actions->addWidget(add);
        layout->addLayout(actions);
        flow = new CoverFlow(page);
        layout->addWidget(flow, 1);
        auto* arrows = new QHBoxLayout;
        auto* previous = new QPushButton(tr("‹"), page);
        auto* next = new QPushButton(tr("›"), page);
        previous->setAccessibleName(tr("Jogo anterior"));
        next->setAccessibleName(tr("Próximo jogo"));
        arrows->addStretch();
        arrows->addWidget(previous);
        arrows->addWidget(next);
        arrows->addStretch();
        layout->addLayout(arrows);
        connect(previous, &QPushButton::clicked, this, [this] { flow->step(-1); flow->setFocus(); });
        connect(next, &QPushButton::clicked, this, [this] { flow->step(1); flow->setFocus(); });
        connect(searchInput, &QLineEdit::textChanged, this, [this] { filterGames(); });
        connect(archive, &QPushButton::clicked, this, [this] { searchOnline(); });
        connect(add, &QPushButton::clicked, this, [this] { importGames(); });
        title = plainLabel({}, page);
        title->setObjectName("title");
        title->setWordWrap(true);
        layout->addWidget(title);
        badge = plainLabel({}, page);
        badge->setObjectName("badge");
        layout->addWidget(badge, 0, Qt::AlignHCenter);
        playButton = new QPushButton(tr("Jogar"), page);
        playButton->setObjectName("play");
        layout->addWidget(playButton, 0, Qt::AlignHCenter);
        activity = plainLabel({}, page);
        activity->setObjectName("activity");
        activity->setWordWrap(true);
        layout->addWidget(activity);
        layout->addSpacing(10);
        connect(playButton, &QPushButton::clicked, this, &Library::play);
        pages->addWidget(page);
        showSelected();
    }

    QVBoxLayout* makePanel() {
        auto* page = new QWidget(pages);
        auto* layout = new QVBoxLayout(page);
        auto* panel = new QWidget(page);
        panel->setObjectName("panel");
        panel->setMaximumWidth(500);
        auto* options = new QVBoxLayout(panel);
        options->setContentsMargins(24, 26, 24, 26);
        options->setSpacing(12);
        layout->addStretch();
        layout->addWidget(panel, 0, Qt::AlignHCenter);
        layout->addStretch();
        pages->addWidget(page);
        return options;
    }

    void makeSession() {
        auto* panel = makePanel();
        session = plainLabel({}, this);
        session->setWordWrap(true);
        panel->addWidget(session);
    }

    void makeSettings() {
        auto* panel = makePanel();
        importButton = new QPushButton(tr("Importar jogos…"));
        auto* choose = new QPushButton(tr("Selecionar emulador…"));
        auto* search = new QPushButton(tr("Buscar no Internet Archive…"));
        auto* demo = new QPushButton(tr("Abrir demonstração"));
        auto* reload = new QPushButton(tr("Voltar ao catálogo local"));
        emuLabel = plainLabel({}, this);
        emuLabel->setWordWrap(true);
        panel->addWidget(importButton);
        panel->addWidget(search);
        panel->addWidget(choose);
        panel->addWidget(emuLabel);
        panel->addWidget(demo);
        panel->addWidget(reload);
        updateEmulatorLabel();

        connect(search, &QPushButton::clicked, this, [this] { searchOnline(); });
        connect(importButton, &QPushButton::clicked, this, [this] { importGames(); });
        connect(choose, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("Selecionar emulador"));
            if (!path.isEmpty()) {
                settings.setValue("player", path);
                updateEmulatorLabel();
            }
        });
        connect(demo, &QPushButton::clicked, this, [this] {
            preview();
            findChild<QTabBar*>()->setCurrentIndex(0);
        });
        connect(reload, &QPushButton::clicked, this, [this] {
            load({});
            findChild<QTabBar*>()->setCurrentIndex(0);
        });
    }

    void importGames() {
        if (pending) return;
        const auto paths = QFileDialog::getOpenFileNames(
            this, tr("Adicionar jogos"), {},
            tr("Imagens de PS1 (*.cue *.bin *.iso *.chd *.pbp);;Todos os arquivos (*)"));
        if (!paths.isEmpty()) load(paths);
    }

    void searchOnline() {
        if (pending) return;
        bool accepted = false;
        const auto query = QInputDialog::getText(
            this, tr("Internet Archive"), tr("Buscar jogo"), QLineEdit::Normal,
            searchInput->text(), &accepted);
        if (accepted && !query.trimmed().isEmpty())
            requestWorker({{"search_archive", query}}, false);
    }

    void filterGames() {
        QList<Game> visible;
        const auto query = searchInput->text().trimmed();
        for (const auto& game : allGames) {
            if (game.title.contains(query, Qt::CaseInsensitive) ||
                game.format.contains(query, Qt::CaseInsensitive))
                visible.append(game);
        }
        flow->setGames(std::move(visible));
    }

    QString emulator() const {
        const auto configured = settings.value("player").toString();
        return configured.isEmpty() ? qEnvironmentVariable("HUB_PLAYER") : configured;
    }

    void updateEmulatorLabel() {
        const auto name = QFileInfo(emulator()).fileName();
        emuLabel->setText(name.isEmpty() ? tr("Emulador não configurado") : name);
    }

    void showSelected() {
        const auto* game = flow->current();
        title->setText(game ? game->title :
            searchInput->text().isEmpty() ? tr("Adicione um jogo para começar") : tr("Nenhum jogo encontrado"));
        badge->setVisible(game != nullptr);

        if (game && !game->available) {
            badge->setText(tr("Arquivo ausente"));
        } else if (game && game->extractBytes > 0) {
            badge->setText(QLocale().formattedDataSize(game->extractBytes));
        } else {
            badge->setText(tr("Pronto"));
        }
        playButton->setEnabled(game && !game->demo && game->available && !pending &&
                               player.state() == QProcess::NotRunning && activeTitle.isEmpty());
    }

    void refreshSession() {
        session->setText(activeTitle.isEmpty() ? tr("Nenhuma sessão em execução")
                                              : tr("Em execução · %1").arg(activeTitle));
        showSelected();
    }

    void play() {
        if (!playButton->isEnabled()) return;
        if (emulator().isEmpty()) {
            notify(tr("Selecione um executável de emulador em Ajustes."));
            return;
        }
        pendingTitle = flow->current()->title;
        requestWorker({{"prepare_id", flow->current()->id}}, true);
    }

    void requestWorker(QJsonObject body, bool prepare) {
        if (pending) return;
        pending = true;
        preparing = prepare;
        if (prepare) activity->setText(tr("Preparando jogo…"));
        else if (body.contains("search_archive")) activity->setText(tr("Buscando no Internet Archive…"));
        else if (body.contains("archive_files")) activity->setText(tr("Consultando arquivos…"));
        else if (body.contains("install_archive")) activity->setText(tr("Iniciando download…"));
        else activity->setText(tr("Carregando biblioteca…"));
        importButton->setEnabled(false);
        showSelected();

        progressBuffer.clear();
        diagnosticsBuffer.clear();
        request = QJsonDocument(body).toJson(QJsonDocument::Compact);
        const auto database = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                                  .filePath("biblioteca.sqlite3");
        const auto script = QDir(QCoreApplication::applicationDirPath()).filePath("hub_service.py");
#ifdef Q_OS_WIN
        const auto program = qEnvironmentVariable("HUB_PYTHON", "py");
        QStringList args = program == "py" ? QStringList{"-3"} : QStringList{};
#else
        const auto program = qEnvironmentVariable("HUB_PYTHON", "python3");
        QStringList args;
#endif
        args << script << database;
        worker.start(program, args);
    }

    void complete(const QString& error = {}) {
        pending = false;
        activity->clear();
        importButton->setEnabled(true);
        showSelected();
        if (!error.isEmpty()) notify(error);
    }

    void receive(int code, QProcess::ExitStatus status) {
        const auto response = QJsonDocument::fromJson(worker.readAllStandardOutput()).object();
        const auto diagnostics = QString::fromUtf8(
            diagnosticsBuffer + progressBuffer + worker.readAllStandardError()).trimmed();
        if (status != QProcess::NormalExit || code != 0 || response.isEmpty()) {
            complete(response.value("error").toString(
                diagnostics.isEmpty() ? tr("O worker não respondeu.") : diagnostics));
            return;
        }
        if (preparing) {
            const auto path = response.value("launch_path").toString();
            if (path.isEmpty()) {
                complete(tr("O worker não preparou o jogo."));
                return;
            }
            activeTitle = pendingTitle;
            player.setWorkingDirectory(QFileInfo(path).absolutePath());
            player.start(emulator(), {path});
            refreshSession();
            complete();
            return;
        }

        if (response.value("archive_files").isArray()) {
            complete();
            showArchiveFiles(response);
            return;
        }
        if (response.value("archive_results").isArray()) {
            complete();
            showArchiveResults(response.value("archive_results").toArray());
            return;
        }

        QList<Game> games;
        for (const auto item : response.value("games").toArray()) {
            const auto game = item.toObject();
            games.append({game["id"].toInteger(), game["title"].toString(),
                          game["format"].toString(), game["path"].toString(),
                          game["extract_bytes"].toInteger(), game["available"].toBool(true)});
        }
        allGames = std::move(games);
        const auto installed = response.value("installed_path").toString();
        if (!installed.isEmpty()) searchInput->clear();
        filterGames();
        if (!installed.isEmpty()) {
            for (const auto& game : allGames) {
                if (game.path == installed) {
                    flow->selectId(game.id);
                    break;
                }
            }
        }

        QStringList errors;
        for (const auto item : response.value("errors").toArray()) {
            const auto error = item.toObject();
            errors.append(tr("%1 — %2").arg(error["file"].toString(), error["message"].toString()));
        }
        complete(errors.join('\n'));
        if (!installed.isEmpty() && errors.isEmpty()) {
            activity->setText(tr("Instalação concluída. Pronto para jogar."));
            flow->setFocus();
        }
    }

    void showArchiveResults(const QJsonArray& results) {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Resultados do Internet Archive"));
        dialog.resize(600, 420);
        QVBoxLayout layout(&dialog);
        auto* list = new QListWidget(&dialog);
        for (const auto value : results) {
            const auto item = value.toObject();
            auto* row = new QListWidgetItem(item.value("title").toString(), list);
            row->setData(Qt::UserRole, item.value("identifier").toString());
        }
        layout.addWidget(list);
        if (results.isEmpty()) layout.addWidget(plainLabel(tr("Nenhum resultado encontrado."), &dialog));
        QDialogButtonBox buttons(QDialogButtonBox::Close, &dialog);
        auto* install = buttons.addButton(tr("Ver arquivos"), QDialogButtonBox::ActionRole);
        connect(install, &QPushButton::clicked, &dialog, [&] {
            const auto* selected = list->currentItem();
            if (!selected) return;
            const auto id = selected->data(Qt::UserRole).toString();
            dialog.accept();
            requestWorker({{"archive_files", id}}, false);
        });
        auto* open = buttons.addButton(tr("Abrir página"), QDialogButtonBox::ActionRole);
        connect(open, &QPushButton::clicked, &dialog, [&] {
            const auto* selected = list->currentItem();
            if (!selected) return;
            const auto id = selected->data(Qt::UserRole).toString().toUtf8();
            const auto url = QUrl(QStringLiteral("https://archive.org/details/") +
                                  QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(id))));
            QDesktopServices::openUrl(url);
        });
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout.addWidget(&buttons);
        dialog.exec();
    }

    void showArchiveFiles(const QJsonObject& response) {
        const auto files = response.value("archive_files").toArray();
        if (files.isEmpty()) {
            notify(tr("Nenhum arquivo CHD, ISO ou PBP disponível para instalação direta."));
            return;
        }
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Escolha o arquivo para instalar"));
        dialog.resize(640, 420);
        QVBoxLayout layout(&dialog);
        auto* list = new QListWidget(&dialog);
        for (const auto value : files) {
            const auto file = value.toObject();
            auto* row = new QListWidgetItem(
                tr("%1 · %2").arg(file.value("name").toString(),
                    QLocale().formattedDataSize(file.value("size").toInteger())), list);
            row->setData(Qt::UserRole, file.value("name").toString());
        }
        layout.addWidget(list);
        QDialogButtonBox buttons(QDialogButtonBox::Cancel, &dialog);
        auto* install = buttons.addButton(tr("Instalar"), QDialogButtonBox::AcceptRole);
        connect(install, &QPushButton::clicked, &dialog, [&] {
            if (!list->currentItem()) return;
            const auto name = list->currentItem()->data(Qt::UserRole).toString();
            const auto id = response.value("identifier").toString();
            dialog.accept();
            requestWorker({{"install_archive", QJsonObject{{"identifier", id}, {"name", name}}}}, false);
        });
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout.addWidget(&buttons);
        dialog.exec();
    }

    void notify(const QString& message) {
        auto* dialog = new QMessageBox(QMessageBox::Information, tr("Hub PS1"), message,
                                       QMessageBox::Ok, this);
        dialog->setTextFormat(Qt::PlainText);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    }

    QProcess worker;
    QProcess player;
    QSettings settings;
    QTimer poll;
    Controller controller;
    QByteArray request;
    QByteArray progressBuffer;
    QByteArray diagnosticsBuffer;
    QList<Game> allGames;
    QString activeTitle;
    QString pendingTitle;
    bool pending = false;
    bool preparing = false;
    QStackedWidget* pages{};
    CoverFlow* flow{};
    QLineEdit* searchInput{};
    QLabel* activity{};
    QLabel* title{};
    QLabel* badge{};
    QLabel* session{};
    QLabel* emuLabel{};
    QPushButton* importButton{};
    QPushButton* playButton{};
};
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName("Hub PS1");
    app.setOrganizationName("Hub PS1");
    app.setStyleSheet(style);
    Library library;
    library.show();
    const auto args = app.arguments().mid(1);
    if (args == QStringList{"--demo"}) library.preview();
    else library.load(args);
    return app.exec();
}
