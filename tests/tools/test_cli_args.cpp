// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include "tools/cli/cli_args.hpp"
#include "tools/cli/version.hpp"

namespace Cli = Mu::Tools::Cli;

class TestToolsCliArgs : public QObject {
    Q_OBJECT

private slots:

    void parsesSandbox_data()
    {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<bool>("json");
        QTest::newRow("human") << QStringList { "sandbox" } << true << false;
        QTest::newRow("json") << QStringList { "sandbox", "--json" } << true << true;
        QTest::newRow("json-value") << QStringList { "sandbox", "--json=xml" } << false << false;
        QTest::newRow("format-option") << QStringList { "sandbox", "--format", "json" } << false << false;
        QTest::newRow("positional") << QStringList { "sandbox", "doc.pdf" } << false << false;
        QTest::newRow("json-positional") << QStringList { "sandbox", "--json", "doc.pdf" } << false << false;
    }

    void parsesSandbox()
    {
        QFETCH(QStringList, arguments);
        QFETCH(bool, valid);
        QFETCH(bool, json);
        arguments.prepend("mupdfng-cli");
        arguments << "--worker" << "custom-worker";
        const auto command = Cli::parseArgs(arguments);
        QCOMPARE(command.kind, Cli::Command::Kind::SandboxCheck);
        QCOMPARE(command.error.empty(), valid);
        if (valid) {
            QCOMPARE(command.sandbox.json, json);
            QCOMPARE(command.sandbox.worker, std::string("custom-worker"));
        }
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Help).contains("sandbox"));
        QVERIFY(!Cli::helpTextFor(Cli::Command::Kind::Help).contains("sandbox-check"));
        QVERIFY(Cli::helpTextFor(command.kind).contains("--worker"));
        QVERIFY(Cli::helpTextFor(command.kind).contains("--json"));
    }

    void rejectsOldSandboxCommands_data()
    {
        QTest::addColumn<QString>("argument");
        QTest::newRow("old-command") << QStringLiteral("sandbox-check");
        QTest::newRow("human") << QStringLiteral("--sandbox-check");
        QTest::newRow("explicit-human") << QStringLiteral("--sandbox-check=human");
        QTest::newRow("json") << QStringLiteral("--sandbox-check=json");
    }

    void rejectsOldSandboxCommands()
    {
        QFETCH(QString, argument);
        const auto command = Cli::parseArgs({ "mupdfng-cli", argument });
        QCOMPARE(command.error, "unknown command: " + argument.toStdString());
    }

    void parsesOcrCommand()
    {
        const Cli::Command command =
            Cli::parseArgs({ "mupdfng-cli", "ocr", "doc.pdf", "3", "--lang", "deu", "--dpi", "150" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.kind, Cli::Command::Kind::Ocr);
        QCOMPARE(command.ocr.file, std::string("doc.pdf"));
        QCOMPARE(command.ocr.page, 3);
        QCOMPARE(command.ocr.language, std::string("deu"));
        QCOMPARE(command.ocr.dpi, 150);
    }

    void ocrDefaultsAreSane()
    {
        const Cli::Command command = Cli::parseArgs({ "mupdfng-cli", "ocr", "doc.pdf" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.ocr.page, 0);
        QCOMPARE(command.ocr.language, std::string("eng"));
        QCOMPARE(command.ocr.dpi, 300);
        QCOMPARE(command.ocr.shared.timeoutSeconds, 120);
        QVERIFY(command.ocr.shared.worker.empty());
        QVERIFY(command.ocr.output.empty());
    }

    void ocrParsesOutputFile()
    {
        const Cli::Command command = Cli::parseArgs({ "mupdfng-cli", "ocr", "doc.pdf", "2", "-o", "out.txt" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.kind, Cli::Command::Kind::Ocr);
        QCOMPARE(command.ocr.page, 2);
        QCOMPARE(command.ocr.output, std::string("out.txt"));
    }

    void ocrValidatesPage()
    {
        const Cli::Command missing = Cli::parseArgs({ "mupdfng-cli", "ocr" });
        QCOMPARE(missing.kind, Cli::Command::Kind::Ocr);
        QVERIFY(!missing.error.empty());

        const Cli::Command invalid = Cli::parseArgs({ "mupdfng-cli", "ocr", "doc.pdf", "banana" });
        QVERIFY(!invalid.error.empty());

        const Cli::Command negative = Cli::parseArgs({ "mupdfng-cli", "ocr", "doc.pdf", "-1" });
        QVERIFY(!negative.error.empty());
    }

    void parsesExportCommand()
    {
        const Cli::Command command =
            Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.pdf", "--pages", "0,2,5" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.kind, Cli::Command::Kind::Export);
        QCOMPARE(command.exportOptions.file, std::string("book.epub"));
        QCOMPARE(command.exportOptions.output, std::string("out.pdf"));
        QCOMPARE(command.exportOptions.format, Cli::ExportFormat::Pdf);
        QCOMPARE(command.exportOptions.pages, std::vector<int>({ 0, 2, 5 }));
    }

    void conversionExportOptions_data()
    {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<int>("format");
        QTest::newRow("md") << QStringLiteral("md") << static_cast<int>(Cli::ExportFormat::Markdown);
        QTest::newRow("markdown") << QStringLiteral("markdown") << static_cast<int>(Cli::ExportFormat::Markdown);
        QTest::newRow("md-upper-case") << QStringLiteral("MD") << static_cast<int>(Cli::ExportFormat::Markdown);
        QTest::newRow("html") << QStringLiteral("html") << static_cast<int>(Cli::ExportFormat::Html);
        QTest::newRow("htm") << QStringLiteral("htm") << static_cast<int>(Cli::ExportFormat::Html);
        QTest::newRow("html-upper-case") << QStringLiteral("HTML") << static_cast<int>(Cli::ExportFormat::Html);
    }

    void conversionExportOptions()
    {
        QFETCH(QString, suffix);
        QFETCH(int, format);
        const QString output = QStringLiteral("out.") + suffix;
        const auto command = Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", output });
        QVERIFY(command.error.empty());
        QCOMPARE(static_cast<int>(command.exportOptions.format), format);
        for (const auto* option : { "--use-layout", "--flatten" }) {
            QVERIFY(!Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", output, option }).error.empty());
        }
        QVERIFY(!Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", output, "--pages", "0" }).error.empty());
    }

    void exportInfersFormatFromSuffix()
    {
        const Cli::Command epub = Cli::parseArgs({ "mupdfng-cli", "export", "book.azw3", "out.EPUB" });
        QVERIFY(epub.error.empty());
        QCOMPARE(epub.exportOptions.format, Cli::ExportFormat::Epub);
        const Cli::Command azw3 = Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.AZW3" });
        QVERIFY(azw3.error.empty());
        QCOMPARE(azw3.exportOptions.format, Cli::ExportFormat::Azw3);
        QVERIFY(!Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.azw3", "--pages", "0" }).error.empty());
        for (const auto* option : { "--use-layout", "--flatten" }) {
            const Cli::Command invalid = Cli::parseArgs({ "mupdfng-cli", "export", "book.azw3", "out.epub", option });
            QVERIFY(!invalid.error.empty());
        }
        QVERIFY(!Cli::parseArgs({ "mupdfng-cli", "export", "book.azw3", "out.epub", "--pages", "0" }).error.empty());
        const Cli::Command xfdf = Cli::parseArgs({ "mupdfng-cli", "export", "doc.pdf", "-o", "out.xfdf" });
        QVERIFY(xfdf.error.empty());
        QCOMPARE(xfdf.exportOptions.format, Cli::ExportFormat::Xfdf);

        const Cli::Command upper = Cli::parseArgs({ "mupdfng-cli", "export", "doc.pdf", "out.XML" });
        QVERIFY(upper.error.empty());
        QCOMPARE(upper.exportOptions.format, Cli::ExportFormat::Xfdf);

        const Cli::Command unknown = Cli::parseArgs({ "mupdfng-cli", "export", "doc.pdf", "out.txt" });
        QCOMPARE(unknown.kind, Cli::Command::Kind::Export);
        QVERIFY(!unknown.error.empty());
    }

    void exportParsesRangesAndDefaults()
    {
        const Cli::Command ranged =
            Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.pdf", "--pages", "1-3,5" });
        QVERIFY(ranged.error.empty());
        QCOMPARE(ranged.exportOptions.pages, std::vector<int>({ 1, 2, 3, 5 }));

        const Cli::Command all = Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "-o", "out.pdf" });
        QVERIFY(all.error.empty());
        QVERIFY(all.exportOptions.pages.empty());
        QVERIFY(!all.exportOptions.useLayout);
    }

    void exportParsesUseLayout()
    {
        const Cli::Command command =
            Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.pdf", "--use-layout" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.kind, Cli::Command::Kind::Export);
        QVERIFY(command.exportOptions.useLayout);
    }

    void exportFlattenOptions_data()
    {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<bool>("valid");
        QTest::newRow("default") << QStringList { "doc.pdf", "out.pdf" } << true;
        QTest::newRow("flatten") << QStringList { "doc.pdf", "out.pdf", "--flatten" } << true;
        QTest::newRow("selected") << QStringList { "doc.pdf", "out.pdf", "--flatten", "--pages", "0,2-4" } << true;
        QTest::newRow("xfdf") << QStringList { "doc.pdf", "out.xfdf", "--flatten" } << false;
        QTest::newRow("layout") << QStringList { "doc.pdf", "out.pdf", "--flatten", "--use-layout" } << false;
    }

    void exportFlattenOptions()
    {
        QFETCH(QStringList, arguments);
        QFETCH(bool, valid);
        QStringList argv { "mupdfng-cli", "export" };
        argv.append(arguments);
        const auto command = Cli::parseArgs(argv);
        QCOMPARE(command.error.empty(), valid);
        QCOMPARE(command.exportOptions.flatten, arguments.contains("--flatten"));
    }

    void parsesImportCommand()
    {
        const Cli::Command command = Cli::parseArgs(
            { "mupdfng-cli", "import", "doc.pdf", "notes.xfdf", "out.pdf", "--password", "secret", "--timeout", "45" });
        QVERIFY(command.error.empty());
        QCOMPARE(command.kind, Cli::Command::Kind::Import);
        QCOMPARE(command.importOptions.file, std::string("doc.pdf"));
        QCOMPARE(command.importOptions.xfdf, std::string("notes.xfdf"));
        QCOMPARE(command.importOptions.output, std::string("out.pdf"));
        QCOMPARE(command.importOptions.shared.password, std::string("secret"));
        QCOMPARE(command.importOptions.shared.timeoutSeconds, 45);
    }

    void importRequiresOperands()
    {
        const Cli::Command missingXfdf = Cli::parseArgs({ "mupdfng-cli", "import", "doc.pdf", "-o", "out.pdf" });
        QCOMPARE(missingXfdf.kind, Cli::Command::Kind::Import);
        QVERIFY(!missingXfdf.error.empty());

        const Cli::Command missingOutput = Cli::parseArgs({ "mupdfng-cli", "import", "doc.pdf", "notes.xfdf" });
        QVERIFY(!missingOutput.error.empty());

        const Cli::Command missingInput = Cli::parseArgs({ "mupdfng-cli", "import", "-o", "out.pdf" });
        QVERIFY(!missingInput.error.empty());

        const Cli::Command help = Cli::parseArgs({ "mupdfng-cli", "import", "--help" });
        QCOMPARE(help.kind, Cli::Command::Kind::Import);
        QVERIFY(help.helpRequested);
        QVERIFY(help.error.empty());
    }

    void exportRequiresExactlyOneOutput()
    {
        const Cli::Command missing = Cli::parseArgs({ "mupdfng-cli", "export", "book.epub" });
        QCOMPARE(missing.kind, Cli::Command::Kind::Export);
        QVERIFY(!missing.error.empty());

        const Cli::Command twice = Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "a.pdf", "-o", "b.pdf" });
        QVERIFY(!twice.error.empty());

        const Cli::Command badPages =
            Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.pdf", "--pages", "3-1" });
        QVERIFY(!badPages.error.empty());

        const Cli::Command unknown =
            Cli::parseArgs({ "mupdfng-cli", "export", "book.epub", "out.pdf", "--bogus", "x" });
        QVERIFY(!unknown.error.empty());
    }

    void helpVersionAndUnknownCommands()
    {
        const Cli::Command missing = Cli::parseArgs({ "mupdfng-cli" });
        QCOMPARE(missing.kind, Cli::Command::Kind::Help);
        QCOMPARE(Cli::parseArgs({ "mupdfng-cli", "--help" }).kind, Cli::Command::Kind::Help);
        QVERIFY(!missing.error.empty());

        const Cli::Command ocrHelp = Cli::parseArgs({ "mupdfng-cli", "ocr", "--help" });
        QCOMPARE(ocrHelp.kind, Cli::Command::Kind::Ocr);
        QVERIFY(ocrHelp.helpRequested);
        QVERIFY(ocrHelp.error.empty());

        const Cli::Command exportHelp = Cli::parseArgs({ "mupdfng-cli", "export", "--help" });
        QCOMPARE(exportHelp.kind, Cli::Command::Kind::Export);
        QVERIFY(exportHelp.helpRequested);
        QVERIFY(exportHelp.error.empty());

        const Cli::Command unknown = Cli::parseArgs({ "mupdfng-cli", "frobnicate" });
        QVERIFY(!unknown.error.empty());

        QVERIFY(!Cli::helpTextFor(Cli::Command::Kind::Help).isEmpty());
        QVERIFY(!Cli::helpTextFor(Cli::Command::Kind::Ocr).isEmpty());
        QVERIFY(!Cli::helpTextFor(Cli::Command::Kind::Export).isEmpty());
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Export).contains(QStringLiteral("--use-layout")));
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Export).contains(QStringLiteral(".html")));
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Help).contains(QStringLiteral("export FILE")));
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Help).contains(QStringLiteral("import FILE")));
        QVERIFY(Cli::helpTextFor(Cli::Command::Kind::Import).contains(QStringLiteral("xfdf")));
    }

    void versionFlagAndText()
    {
        for (const QString& flag : { QStringLiteral("--version"), QStringLiteral("-V") }) {
            const Cli::Command command = Cli::parseArgs({ "mupdfng-cli", flag });
            QCOMPARE(command.kind, Cli::Command::Kind::Version);
            QVERIFY(command.error.empty());
        }
        // Tracks the manifest and the supplied engine version without hardcoding them.
        const QString engineVersion = QString::fromUtf8(::Mu::MUPDF_VERSION.data());
        const QString text = Cli::versionText(engineVersion, QStringLiteral("Worker"));
        QVERIFY(text.startsWith(QStringLiteral("mupdfng-cli ")));
        QVERIFY(text.contains(QString::fromUtf8(::Mu::VERSION.data())));
        QVERIFY(text.contains(QStringLiteral("Worker: MuPDF")));
        QVERIFY(text.contains(engineVersion));
    }

    void versionLibraryOrigin_data()
    {
        QTest::addColumn<int>("systemMuPdf");
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("engineLine");
        QTest::newRow("bundled-worker") << 0 << QStringLiteral("Worker")
                                        << QStringLiteral("Worker: MuPDF 1.2.3 (bundled, patched)");
        QTest::newRow("system-worker") << 1 << QStringLiteral("Worker")
                                       << QStringLiteral("Worker: MuPDF 1.2.3 (system library)");
        QTest::newRow("build-time-fallback") << -1 << QString() << QStringLiteral("MuPDF 1.2.3");
    }

    void versionLibraryOrigin()
    {
        QFETCH(int, systemMuPdf);
        QFETCH(QString, source);
        QFETCH(QString, engineLine);
        const std::optional<bool> origin = systemMuPdf < 0 ? std::nullopt : std::optional<bool>(systemMuPdf != 0);
        const QString expected =
            QStringLiteral("mupdfng-cli %1\n%2\n").arg(QString::fromUtf8(::Mu::VERSION.data()), engineLine);
        QCOMPARE(Cli::versionText(QStringLiteral("1.2.3"), source, origin, { }), expected);
    }

    void versionGitBuild_data()
    {
        QTest::addColumn<std::string>("gitBuild");
        QTest::addColumn<QString>("suffix");
        QTest::newRow("release-or-archive") << std::string() << QString();
        QTest::newRow("git") << std::string("0a52671") << QStringLiteral(" [git build 0a52671]");
        QTest::newRow("dirty") << std::string("0a52671 - dirty") << QStringLiteral(" [git build 0a52671 - dirty]");
    }

    void versionGitBuild()
    {
        QFETCH(std::string, gitBuild);
        QFETCH(QString, suffix);
        const QString expected = QStringLiteral("mupdfng-cli %1%2\nWorker: MuPDF 1.2.3 (bundled, patched)\n")
                                     .arg(QString::fromUtf8(::Mu::VERSION.data()), suffix);
        QCOMPARE(Cli::versionText(QStringLiteral("1.2.3"), QStringLiteral("Worker"), false, gitBuild), expected);
    }

    void parsesPageLists()
    {
        std::vector<int> pages;
        std::string error;
        QVERIFY(Cli::parsePageList("", pages, error));
        QVERIFY(pages.empty());
        QVERIFY(Cli::parsePageList("4", pages, error));
        QCOMPARE(pages, std::vector<int>({ 4 }));
        QVERIFY(Cli::parsePageList("0,2-4", pages, error));
        QCOMPARE(pages, std::vector<int>({ 0, 2, 3, 4 }));
        QVERIFY(!Cli::parsePageList("a", pages, error));
        QVERIFY(!Cli::parsePageList("2-", pages, error));
        QVERIFY(!Cli::parsePageList("1,,2", pages, error));
    }
};

QTEST_GUILESS_MAIN(TestToolsCliArgs)

#include "test_cli_args.moc"
