#include <QAbstractItemView>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const QString stylesheet = QStringLiteral(R"CSS(
    QWidget { background: #15171e; color: #eaeaf3; }
    QFrame#sidebar { background: #101118; border-right: 1px solid #292b37; }
    QFrame#sidebar QLabel { background: transparent; }
    QLabel#brand { font-size: 23px; font-weight: bold; }
    QLabel#pageTitle { font-size: 34px; font-weight: bold; }
    QLabel#nav { background: #26213b; color: #d5c8ff; border-radius: 8px;
                  padding: 10px 13px; font-weight: bold; }
    QLabel[muted="true"] { color: #a7a9bc; }
    QFrame#collection { background: #1c1e29; border: 1px solid #343647;
                        border-radius: 12px; }
    QFrame#collection QLabel { background: transparent; }
    QLineEdit, QPushButton { min-height: 34px; padding: 2px 12px; border-radius: 7px;
                             border: 1px solid #414357; background: #222433; }
    QLineEdit:focus, QPushButton:focus { border: 1px solid #b49af8; }
    QPushButton:hover { background: #303349; }
    QPushButton#primary { background: #c2acf9; color: #201635; font-weight: bold; }
    QPushButton#primary:hover { background: #d1c0fc; }
    QPushButton:disabled { color: #a0a1b2; background: #2c2e3b; }
    QTableView { background: #1c1e29; alternate-background-color: #222432;
                 selection-background-color: #3a3055; selection-color: #fff;
                 border: 0; outline: 0; }
    QTableView::item { padding: 5px 9px; }
    QHeaderView::section { padding: 8px; background: #282a38; color: #c1c3d2;
                           border: 0; font-weight: bold; }
)CSS");

QLabel* label(const QString& text, QWidget* parent, bool muted = false) {
    auto* result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    result->setProperty("muted", muted);
    return result;
}

class Library final : public QWidget {
public:
    Library() {
        setWindowTitle(tr("Hub PS1 — Biblioteca"));
        resize(1080, 680);
        setMinimumSize(760, 490);

        auto* shell = new QHBoxLayout(this);
        shell->setContentsMargins(0, 0, 0, 0);
        shell->setSpacing(0);

        auto* sidebar = new QFrame(this);
        sidebar->setObjectName("sidebar");
        sidebar->setFixedWidth(188);
        auto* navigation = new QVBoxLayout(sidebar);
        navigation->setContentsMargins(20, 30, 20, 20);
        navigation->setSpacing(12);
        auto* brand = label(tr("Hub PS1"), sidebar);
        brand->setObjectName("brand");
        navigation->addWidget(brand);
        navigation->addSpacing(18);
        auto* nav = label(tr("Biblioteca"), sidebar);
        nav->setObjectName("nav");
        navigation->addWidget(nav);
        navigation->addStretch();
        navigation->addWidget(label(tr("PlayStation 1"), sidebar, true));
        shell->addWidget(sidebar);

        auto* content = new QWidget(this);
        auto* body = new QVBoxLayout(content);
        body->setContentsMargins(32, 28, 32, 22);
        body->setSpacing(14);
        auto* title = label(tr("Biblioteca"), content);
        title->setObjectName("pageTitle");
        body->addWidget(title);
        body->addWidget(label(tr("Catálogo de imagens locais de PlayStation 1"), content, true));

        auto* actions = new QHBoxLayout;
        auto* search = new QLineEdit(content);
        search->setPlaceholderText(tr("Buscar por título ou formato"));
        search->setAccessibleName(tr("Buscar por título ou formato"));
        search->setClearButtonEnabled(true);
        importButton = new QPushButton(tr("Importar arquivos…"), content);
        importButton->setObjectName("primary");
        actions->addWidget(search, 1);
        actions->addWidget(importButton);
        body->addLayout(actions);

        auto* collection = new QFrame(content);
        collection->setObjectName("collection");
        auto* list = new QVBoxLayout(collection);
        list->setContentsMargins(12, 12, 12, 12);
        count = label({}, collection, true);
        list->addWidget(count);
        table = new QTableView(collection);
        table->setAlternatingRowColors(true);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setShowGrid(false);
        table->verticalHeader()->hide();
        table->verticalHeader()->setDefaultSectionSize(39);
        model.setHorizontalHeaderLabels({tr("Título"), tr("Formato"), tr("Tamanho")});
        filter.setSourceModel(&model);
        filter.setFilterKeyColumn(-1);
        filter.setFilterCaseSensitivity(Qt::CaseInsensitive);
        table->setModel(&filter);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table->setColumnWidth(1, 100);
        table->setColumnWidth(2, 112);
        list->addWidget(table, 1);
        empty = label({}, collection, true);
        empty->setAlignment(Qt::AlignCenter);
        list->addWidget(empty, 1);
        body->addWidget(collection, 1);

        auto* footer = new QHBoxLayout;
        status = label({}, content, true);
        status->setWordWrap(true);
        folderButton = new QPushButton(tr("Abrir pasta do arquivo"), content);
        folderButton->setEnabled(false);
        footer->addWidget(status, 1);
        footer->addWidget(folderButton);
        body->addLayout(footer);
        shell->addWidget(content, 1);

        connect(search, &QLineEdit::textChanged, this, [this](const QString& text) {
            filter.setFilterFixedString(text);
            updateCount();
        });
        connect(table->selectionModel(), &QItemSelectionModel::selectionChanged,
                this, [this] {
                    folderButton->setEnabled(table->selectionModel()->hasSelection());
                });
        connect(folderButton, &QPushButton::clicked, this, [this] {
            const auto selected = table->selectionModel()->selectedRows();
            if (selected.isEmpty()) return;
            const QFileInfo file(selected.first().data(Qt::UserRole + 1).toString());
            if (!file.isFile() ||
                !QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()))) {
                status->setText(tr("O arquivo ou sua pasta não está disponível."));
            }
        });
        connect(importButton, &QPushButton::clicked, this, [this] {
            const auto paths = QFileDialog::getOpenFileNames(
                this, tr("Importar imagens de PS1"), {},
                tr("Imagens de PS1 (*.cue *.bin *.iso *.chd *.pbp);;Todos os arquivos (*)"));
            if (!paths.isEmpty()) load(paths);
        });
        connect(&worker, &QProcess::started, this, [this] {
            worker.write(request);
            worker.closeWriteChannel();
        });
        connect(&worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                finish(tr("Não foi possível iniciar o Python 3.10+. %1").arg(worker.errorString()));
            }
        });
        connect(&worker, &QProcess::finished, this, &Library::receive);
        updateCount();
    }

    ~Library() override {
        disconnect(&worker, nullptr, this, nullptr);
        if (worker.state() != QProcess::NotRunning) {
            worker.kill();
            worker.waitForFinished();
        }
    }

    void load(const QStringList& paths) {
        importButton->setEnabled(false);
        status->setText(paths.isEmpty() ? tr("Carregando biblioteca…") : tr("Importando arquivos…"));
        request = QJsonDocument(QJsonObject{{"paths", QJsonArray::fromStringList(paths)}})
                      .toJson(QJsonDocument::Compact);
        const auto database = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                                  .filePath("biblioteca.sqlite3");
        const auto script = QDir(QCoreApplication::applicationDirPath()).filePath("hub_service.py");
#ifdef Q_OS_WIN
        const auto program = qEnvironmentVariable("HUB_PYTHON", "py");
        QStringList arguments = program == "py" ? QStringList{"-3"} : QStringList{};
#else
        const auto program = qEnvironmentVariable("HUB_PYTHON", "python3");
        QStringList arguments;
#endif
        arguments << script << database;
        worker.start(program, arguments);
    }

private:
    void updateCount() {
        const auto shown = filter.rowCount();
        count->setText(tr("%1 de %2 arquivos").arg(shown).arg(model.rowCount()));
        table->setVisible(shown > 0);
        empty->setVisible(shown == 0);
        empty->setText(model.rowCount() == 0
                           ? tr("Importe um arquivo para começar sua biblioteca.")
                           : tr("Nenhum arquivo corresponde à busca."));
    }

    void finish(const QString& message) {
        status->setText(message);
        importButton->setEnabled(true);
        updateCount();
    }

    void receive(int exitCode, QProcess::ExitStatus exitStatus) {
        const auto response = QJsonDocument::fromJson(worker.readAllStandardOutput()).object();
        const auto stderrOutput = QString::fromUtf8(worker.readAllStandardError()).trimmed();
        if (exitStatus != QProcess::NormalExit || exitCode != 0 ||
            !response.value("games").isArray()) {
            const auto detail = response.value("error").toString(stderrOutput);
            finish(detail.isEmpty() ? tr("O worker não retornou a biblioteca.")
                                    : tr("Falha ao carregar a biblioteca. %1").arg(detail));
            return;
        }

        model.removeRows(0, model.rowCount());
        for (const auto entry : response.value("games").toArray()) {
            const auto game = entry.toObject();
            const auto path = game.value("path").toString();
            auto* title = new QStandardItem(game.value("title").toString());
            title->setData(path, Qt::UserRole + 1);
            title->setToolTip(path);
            model.appendRow({title,
                new QStandardItem(game.value("format").toString()),
                new QStandardItem(QLocale().formattedDataSize(game.value("bytes").toInteger()))});
        }

        const auto added = response.value("added").toInt();
        const auto errors = response.value("errors").toArray();
        if (errors.isEmpty()) {
            finish(added > 0 ? tr("Arquivos adicionados: %1").arg(added)
                             : tr("Biblioteca atualizada."));
            return;
        }

        QStringList details;
        for (const auto entry : errors) {
            const auto error = entry.toObject();
            details << tr("%1 — %2").arg(error.value("file").toString(),
                                        error.value("message").toString());
        }
        finish(tr("Adicionados: %1 · com erro: %2").arg(added).arg(errors.size()));
        QMessageBox message(QMessageBox::Warning, tr("Importação parcial"),
                            tr("Alguns arquivos não puderam ser catalogados."),
                            QMessageBox::Ok, this);
        message.setDetailedText(details.join('\n'));
        message.exec();
    }

    QProcess worker;
    QByteArray request;
    QStandardItemModel model;
    QSortFilterProxyModel filter;
    QTableView* table{};
    QLabel* count{};
    QLabel* empty{};
    QLabel* status{};
    QPushButton* importButton{};
    QPushButton* folderButton{};
};
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName("Hub PS1");
    app.setOrganizationName("Hub PS1");
    app.setStyleSheet(stylesheet);
    Library library;
    library.show();
    library.load(app.arguments().mid(1));
    return app.exec();
}
