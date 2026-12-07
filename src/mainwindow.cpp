#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "config.h"

#include "controller.h"
#include "auto_updater.h"

#include <QTableWidgetItem>
#include <QSettings>
#include <QTimer>
#include <QNetworkRequest>
#include <QMessageBox>
#include <QDesktopServices>
#include <QUrlQuery>
#include <QFileDialog>
#include <QStorageInfo>
#include <QProgressDialog>
#include <QStandardPaths>

#include "spdlog/spdlog.h"

#include "spdlog/sinks/qt_sinks.h"
#include "spdlog/sinks/rotating_file_sink.h"

#include "pugixml.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <filesystem>
#include <utility>
#include <fstream>
#include <sstream>

enum class FSEQColumn : int { Enabled = 0, FileName, DataModified };

MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    m_ui(new Ui::MainWindow)
{
    QCoreApplication::setApplicationName(PROJECT_NAME);
    QCoreApplication::setApplicationVersion(PROJECT_VER);
    m_ui->setupUi(this);

    auto const log_name{ "log.txt" };

    m_appdir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    std::filesystem::create_directory(m_appdir.toStdString());
    QString logdir = m_appdir + "/log/";
    std::filesystem::create_directory(logdir.toStdString());

    try
    {
        auto file{ std::string(logdir.toStdString() + log_name) };
        auto rotating = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(file, 1024 * 1024, 5, false);

        m_logger = std::make_shared<spdlog::logger>(PROJECT_NAME, rotating);
        m_logger->flush_on(spdlog::level::debug);
        m_logger->set_level(spdlog::level::debug);
        m_logger->set_pattern("[%D %H:%M:%S] [%L] %v");
        spdlog::register_logger(m_logger);
    }
    catch (std::exception& /*ex*/)
    {
        QMessageBox::warning(this, "Logger Failed", "Logger Failed To Start.");
    }
    m_title = windowTitle();
    setWindowTitle(m_title + " v" + PROJECT_VER);

    m_settings = std::make_unique< QSettings>(m_appdir + "/settings.txt", QSettings::IniFormat);

    on_checkBoxSparse_stateChanged(0);
    searchForUSBs();
    auto homeDir = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    auto fseqFolder = m_settings->value("FSEQFolder", homeDir).toString();
    if (!fseqFolder.isEmpty() && QDir().exists(fseqFolder))
    {
        m_fseqFolder = fseqFolder;
		setWindowTitle(m_title + " - " + m_fseqFolder);
        searchForFSEQs();
    }

    auto subFolder = m_settings->value("SubFolder").toString();
    if (!subFolder.isEmpty())
    {
		m_ui->lineEditSubFolder->setText(subFolder);
    }

    m_ui->tableWidgetFSEQs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_ui->tableWidgetFSEQs, &QWidget::customContextMenuRequested, this, &MainWindow::displayContextMenu);

    m_updater = std::make_unique<AutoUpdater>(this);
    connect(m_updater.get(), &AutoUpdater::updateError, this, [](int code, const QString& message) {
        QMessageBox::warning(nullptr, "Update Check Failed", QString("Update check failed: %1 - %2").arg(code).arg(message));
        });

    connect(m_updater.get(), &AutoUpdater::updateCheckFinished, this, [this](bool updateAvailable, const VersionInfo& info) {
        if (updateAvailable) {
            QString msg = QString("A new version of %1 is available!\n\nVersion: %2\n\nRelease Notes:\n%3\n\nDo you want to download it now?")
                .arg(PROJECT_NAME)
                .arg(info.Version)
                .arg(info.Changes);
            auto ret = QMessageBox::question(this, "Update Available", msg, QMessageBox::Yes | QMessageBox::No);
            if (ret == QMessageBox::Yes) {
                m_updater->downloadUpdateFile(info.UpdateUrl);
            }
        }
       });
#if defined _WIN32
	m_updater->checkForUpdates(false);
#endif
}

MainWindow::~MainWindow()
{
    delete m_ui;
}

void MainWindow::on_actionSet_Folder_triggered()
{
    auto const homeDir = m_fseqFolder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::HomeLocation) : m_fseqFolder;
    auto const dir = QFileDialog::getExistingDirectory(this, "Select FSEQ Folder", homeDir);

    if (!dir.isEmpty())
    {
        m_fseqFolder = dir;
        m_settings->setValue("FSEQFolder", m_fseqFolder);
        setWindowTitle(m_title + " - " + m_fseqFolder);
        searchForFSEQs();
    }
}

void MainWindow::on_actionOpen_xLights_Controller_File_triggered()
{
    auto const homeDir = QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    auto const fn = QFileDialog::getOpenFileName(this, "Select xLights Controller File", homeDir, "xLights Controller Files (xlights_networks.xml)");

    if (!fn.isEmpty())
    {
        //m_ui->lineEditController->setText(fn);
        m_settings->setValue("xLightsControllerFile", fn);
        loadControllerFile(fn);
    }
}

void MainWindow::on_actionView_FSEQ_Header_triggered()
{
    auto const homeDir = m_fseqFolder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::HomeLocation) : m_fseqFolder;
    auto const fn = QFileDialog::getOpenFileName(this, "Select FSEQ File", homeDir, "FSEQ Files (*.fseq *.eseq)");

    if (!fn.isEmpty())
    {
        std::unique_ptr<FSEQFile> src(FSEQFile::openFSEQFile(fn.toStdString()));
        if (nullptr == src) {
            spdlog::critical("Error opening input file: {}", fn.toStdString());
            return;
        }
        QString info;
        info += QString("File: %1\n").arg(src->getFilename().c_str());
        info += QString("Version: %1.%2\n").arg(src->getVersionMajor()).arg(src->getVersionMinor());
        info += QString("Channels: %1\n").arg(src->getChannelCount());
        info += QString("Frames: %1\n").arg(src->getNumFrames());
        info += QString("Step Time: %1 ms\n").arg(src->getStepTime());
        info += QString("Total Time: %1 ms\n").arg(src->getTotalTimeMS());
        if (src->getVersionMajor() == 2 ) {
            V2FSEQFile* f = (V2FSEQFile*)src.get();
            info += QString("Compression: %1\n").arg(f->CompressionTypeString().c_str());
            info += QString("Sparse Ranges:\n");
            for (const auto& a : f->m_sparseRanges) {
                info += QString("Start: %1 Len: %2\n").arg(a.first).arg(a.second);
            }
        }
        QMessageBox::information(this, "FSEQ File Info", info);
    }
}

void MainWindow::on_actionExit_triggered()
{
    close();
}

void MainWindow::on_actionOpen_Log_triggered()
{
    auto logpath = m_appdir + "/log/" + "log.txt";
    if (QFile::exists(logpath))
    {
        QDesktopServices::openUrl(QUrl::fromLocalFile(logpath));
    }
    else
    {
        QMessageBox::warning(this, "No Log File", "No log file found to open.");
    }
}

void MainWindow::on_actionAbout_triggered() 
{    
    QString about_text = QString("<b>Controller FSEQ Gen</b><br>Version: %2<br><br>"
        "A tool to convert xLights FSEQ files to a Specific Controller SD Cards.<br><br>"
        "Developed by Scott</a>.<br><br>"
        "This software is provided 'as-is', without any express or implied warranty. "
        "In no event will the authors be held liable for any damages arising from the use of this software.<br><br>"
        "Licensed under the MIT License. See the LICENSE file for details.")
        
        .arg(PROJECT_VER);
    QMessageBox::about(this, "About", about_text);
}

void MainWindow::on_actionAbout_QT_triggered()
{
    QMessageBox::aboutQt(this, "About Qt");
}

void MainWindow::on_pushButtonRefresh_clicked()
{
    searchForUSBs();
}

void MainWindow::on_pushButtonExport_clicked()
{
    if (m_ui->comboBoxSDCard->currentIndex() < 0) {
        QMessageBox::warning(this, "No SD Card Selected", "Please select an SD Card from the dropdown.");
        return;
    }
    if (m_ui->tableWidgetFSEQs->rowCount() == 0) {
        QMessageBox::warning(this, "No FSEQ Files", "No FSEQ files found to export.");
        return;
    }
    QString sdcardPath = m_ui->comboBoxSDCard->currentData().toString();
    if (sdcardPath.isEmpty()) {
        m_logger->warn("The selected SD Card path is invalid: {}", sdcardPath.toStdString());
        QMessageBox::warning(this, "Invalid SD Card Path", "The selected SD Card path is invalid.");
        return;
    }
    m_settings->setValue("LastSD", sdcardPath);
    QString subfolder = m_ui->lineEditSubFolder->text();
    if (!subfolder.isEmpty())
    {
        QDir().mkpath(sdcardPath + QDir::separator() + subfolder);
        sdcardPath += subfolder + QDir::separator();
        m_settings->setValue("SubFolder", subfolder);
    }
    saveFSEQCheck();
    //m_settings->sync();

    int const startChannel = m_ui->spinBoxStartChannel->value();
    int const endChannel = m_ui->spinBoxEndChannel->value();
    auto const compression_level = m_ui->spinBoxCompressionLevel->value();
    bool const sparse = m_ui->checkBoxSparse->isChecked();
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    if (sparse) {
        ranges.push_back(std::pair<uint32_t, uint32_t>(startChannel - 1, endChannel)); // start channel is 1-based
    }
    int major_ver { 2 };
    int minor_ver { 2 };

    auto const s_version = m_ui->comboBoxVersion->currentText();
    if (s_version.contains('.')) {
        auto const versions = s_version.split('.');
        if (versions.size() == 2) {
            major_ver = versions[0].toInt();
            minor_ver = versions[1].toInt();
        }
    } else {
        major_ver = s_version.toInt();
    }

    V2FSEQFile::CompressionType compressionType = V2FSEQFile::CompressionType::none;
    if (m_ui->comboBoxCompression->currentIndex() == 0) {
        compressionType = V2FSEQFile::CompressionType::zstd;
    } else if (m_ui->comboBoxCompression->currentIndex() == 1) {
        compressionType = V2FSEQFile::CompressionType::zlib;
    }
    QProgressDialog progress("Exporting FSEQ Files...", "Abort", 0, m_ui->tableWidgetFSEQs->rowCount(), this);
    bool working { true };
    for (int row = 0; row < m_ui->tableWidgetFSEQs->rowCount(); ++row) {
        QTableWidgetItem* checkBoxItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::Enabled));
        progress.setValue(row);
        if (checkBoxItem && checkBoxItem->checkState() == Qt::Checked) {
            QTableWidgetItem* fileItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::FileName));
            if (fileItem) {
                progress.setLabelText(QString("Exporting %1...").arg(fileItem->text()));
                QCoreApplication::processEvents();
                QString const filePath = fileItem->toolTip();
                if (!filePath.isEmpty()) {
                    QString outPath = sdcardPath + fileItem->text();
                    m_logger->info("Exporting {} to {}", filePath.toStdString(), outPath.toStdString());
                    working &= exportFSEQFile(filePath.toStdString(), outPath.toStdString(), major_ver, minor_ver, compressionType, ranges, sparse, compression_level);
                }
            }
        }
        if (progress.wasCanceled()) {
            break;
        }
    }
    if (!working) {
        QMessageBox::warning(this, "Export Error", "One or more FSEQ files failed to export. See log for details.");
        return;
    }
    QMessageBox::information(this, "Export Complete", "FSEQ files have been exported to the SD Card.");
}

void MainWindow::on_pushButtonExportAll_clicked()
{
    if (m_ui->comboBoxSDCard->currentIndex() < 0) {
        QMessageBox::warning(this, "No SD Card Selected", "Please select an SD Card from the dropdown.");
        return;
    }
    if (m_ui->tableWidgetFSEQs->rowCount() == 0) {
        QMessageBox::warning(this, "No FSEQ Files", "No FSEQ files found to export.");
        return;
    }
    QString sdcardPath = m_ui->comboBoxSDCard->currentData().toString();
    if (sdcardPath.isEmpty()) {
        m_logger->warn("The selected SD Card path is invalid: {}", sdcardPath.toStdString());
        QMessageBox::warning(this, "Invalid SD Card Path", "The selected SD Card path is invalid.");
        return;
    }
    m_settings->setValue("LastSD", sdcardPath);
    QString subfolder = m_ui->lineEditSubFolder->text();
    if (!subfolder.isEmpty())
    {
        QDir().mkpath(sdcardPath + QDir::separator() + subfolder);
		sdcardPath += subfolder + QDir::separator();
        m_settings->setValue("SubFolder", subfolder);
    }
    saveFSEQCheck();
    //m_settings->sync();

    auto const compression_level = m_ui->spinBoxCompressionLevel->value();
    auto const sparse = m_ui->checkBoxSparse->isChecked();
    int major_ver{ 2 };
    int minor_ver{ 2 };

    auto const s_version = m_ui->comboBoxVersion->currentText();
    if (s_version.contains('.')) {
        auto const versions = s_version.split('.');
        if (versions.size() == 2) {
            major_ver = versions[0].toInt();
            minor_ver = versions[1].toInt();
        }
    } else {
        major_ver = s_version.toInt();
    }

    V2FSEQFile::CompressionType compressionType = V2FSEQFile::CompressionType::none;
    if (m_ui->comboBoxCompression->currentIndex() == 0) {
        compressionType = V2FSEQFile::CompressionType::zstd;
    } else if (m_ui->comboBoxCompression->currentIndex() == 1) {
        compressionType = V2FSEQFile::CompressionType::zlib;
    }
    auto skip_active = m_settings->value("SkipActive", true).toBool();
    QProgressDialog progress("Exporting FSEQ Files...", "Abort", 0, m_ui->tableWidgetFSEQs->rowCount() * m_controllers.size(), this);
    bool working{ true };
    for(int c = 0; c < m_controllers.size(); ++c) {
        auto const& controller = m_controllers[c];

        if(skip_active && controller.state == ACTIVESTATE::INACTIVE)
        {
            m_logger->info("Skipping Inactive Controller: {}", controller.name);
            continue;
		}

        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        if (sparse) {
            ranges.push_back(std::pair<uint32_t, uint32_t>(controller.start_channel - 1, controller.channels)); // start_channel is 1-based
        }
        for (int row = 0; row < m_ui->tableWidgetFSEQs->rowCount(); ++row) {
            QTableWidgetItem* checkBoxItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::Enabled));
            progress.setValue(c * m_ui->tableWidgetFSEQs->rowCount() + row);
            if (checkBoxItem && checkBoxItem->checkState() == Qt::Checked) {
                QTableWidgetItem* fileItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::FileName));
                if (fileItem) {
                    progress.setLabelText(QString("Exporting %1 to %2...").arg(fileItem->text()).arg(controller.name.c_str()));
                    QCoreApplication::processEvents();
                    QString const filePath = fileItem->toolTip();
                    if (!filePath.isEmpty()) {
                        QString outPath = sdcardPath + fileItem->text();
                        if (m_controllers.size() > 1) {
                            QDir().mkpath(sdcardPath + QDir::separator() + controller.name.c_str());
                            outPath = sdcardPath + controller.name.c_str() + QDir::separator() + fileItem->text();
                        }
                        m_logger->info("Exporting {} to {}", filePath.toStdString(), outPath.toStdString());
                        working &= exportFSEQFile(filePath.toStdString(), outPath.toStdString(), major_ver, minor_ver, compressionType, ranges, sparse, compression_level);
                    }
                }
            }
            if (progress.wasCanceled()) {
                break;
            }
        }
        if (progress.wasCanceled()) {
            break;
        }
    }
    if (!working) {
        QMessageBox::warning(this, "Export Error", "One or more FSEQ files failed to export. See log for details.");
        return;
    }
    QMessageBox::information(this, "Export Complete", "FSEQ files have been exported to the SD Card.");
}

void MainWindow::on_comboBoxController_currentIndexChanged(int)
{
    int idx = m_ui->comboBoxController->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(m_controllers.size())) {
        return;
    }
    auto const& controller = m_controllers[idx];

    m_ui->spinBoxStartChannel->setValue(controller.start_channel);
    m_ui->spinBoxEndChannel->setValue(controller.channels);
    //m_logger->info("Selected Controller: {} at {} with {} channels starting at {}", controller.name, controller.ip, controller.totalChannels, controller.startChannel);
}

void MainWindow::on_checkBoxSparse_stateChanged(int)
{
    if (m_ui->checkBoxSparse->isChecked()) {
        m_ui->spinBoxStartChannel->setEnabled(true);
        m_ui->spinBoxEndChannel->setEnabled(true);
    } else {
        m_ui->spinBoxStartChannel->setEnabled(false);
        m_ui->spinBoxEndChannel->setEnabled(false);
    }
}

void MainWindow::refreshList(QFileInfoList const& files)
{
    auto UnCheckedFSEQs = m_settings->value("UnCheckedFSEQs").toStringList();

    auto SetItem = [&](int row, FSEQColumn col, QString const& text)
        {
            m_ui->tableWidgetFSEQs->setItem(row, std::to_underlying(col), new QTableWidgetItem());
            m_ui->tableWidgetFSEQs->item(row, std::to_underlying(col))->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            m_ui->tableWidgetFSEQs->item(row, std::to_underlying(col))->setText(text);
        };
    m_ui->tableWidgetFSEQs->clearContents();
    
    m_ui->tableWidgetFSEQs->setRowCount(0);
    m_ui->tableWidgetFSEQs->setRowCount(files.size());
    int row = 0;

    for (const QFileInfo& fileInfo : files) {
        QTableWidgetItem* checkBoxItem = new QTableWidgetItem();
        checkBoxItem->setFlags(checkBoxItem->flags() | Qt::ItemIsUserCheckable);
        checkBoxItem->setCheckState(Qt::Checked);
        if (UnCheckedFSEQs.contains(fileInfo.fileName()))
        {
            checkBoxItem->setCheckState(Qt::Unchecked);
        }
        m_ui->tableWidgetFSEQs->setItem(row, std::to_underlying(FSEQColumn::Enabled), checkBoxItem);
        SetItem(row, FSEQColumn::FileName, fileInfo.fileName());
        m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::FileName))->setToolTip(fileInfo.absoluteFilePath());
        SetItem(row, FSEQColumn::DataModified, fileInfo.lastModified().toString(Qt::ISODate));
        row++;
    }
    m_ui->tableWidgetFSEQs->resizeColumnsToContents();
    m_ui->tableWidgetFSEQs->horizontalHeader()->setStretchLastSection(true);
}

void MainWindow::saveFSEQCheck()
{
    QStringList unchecked;
    for (int row = 0; row < m_ui->tableWidgetFSEQs->rowCount(); ++row) {
        QTableWidgetItem* checkBoxItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::Enabled));
        
        if (checkBoxItem && checkBoxItem->checkState() == Qt::Unchecked) {

            QTableWidgetItem* fileItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::FileName));
            if (fileItem) {
                unchecked.append(fileItem->text());
            }
        }
    }
    m_settings->setValue("UnCheckedFSEQs", unchecked);
    m_settings->sync();
}

void MainWindow::loadControllerFile(const QString& filename)
{
    m_logger->info("Loading xLights Controller File: {}", filename.toStdString());
    m_ui->comboBoxController->clear();
    m_controllers.clear();
    pugi::xml_document doc;

    pugi::xml_parse_result result = doc.load_file(filename.toStdString().c_str());
    pugi::xml_node networks = doc.child("Networks");
    if(!networks) {
        m_logger->error("No Networks node found in the controller file: {}", filename.toStdString());
        return;
    }
    uint64_t startChannel{ 1 };
    for (pugi::xml_node controller = networks.child("Controller"); controller; controller = controller.next_sibling("Controller")) {
        auto name = controller.attribute("Name").value();
        auto ip = controller.attribute("IP").value();
        auto active_state = controller.attribute("ActiveState").value();

        int totalChannels = {0};
        for (pugi::xml_node network = controller.child("network"); network; network = network.next_sibling("network")) {
            int size = network.attribute("MaxChannels").as_int();
            totalChannels += size;
        }
        if(totalChannels != 0) {
            m_logger->debug("Found Controller: {} at {} {} with {} channels starting at {} ", name, ip, active_state, totalChannels, startChannel );
            m_controllers.emplace_back(name, ip, startChannel, totalChannels, Controller::EncodeActiveState(active_state));
            m_ui->comboBoxController->addItem(QString("%1 (%2) (%3)").arg(name).arg(ip).arg(active_state));
        } else {
            m_logger->warn("Found Controller: {} at {} with 0 channels, skipping", name, ip);
        }
        startChannel += totalChannels;
    }
}

void MainWindow::searchForFSEQs()
{
    QDir dir(m_fseqFolder);
    QFileInfoList files = dir.entryInfoList(QStringList() << "*.fseq", QDir::Files | QDir::NoDotAndDotDot);

    if (files.isEmpty()) {
        m_logger->warn("No .fseq files found in the directory: {}", m_fseqFolder.toStdString());
        return;
    }
    refreshList(files);

    auto const file = m_fseqFolder + QDir::separator() + "xlights_networks.xml";

    if (QFile::exists(file)) {
        loadControllerFile(file);
    } else {
        m_logger->warn("No xLights Controller File found in the FSEQ folder.");
    }
}
void MainWindow::searchForUSBs()
{
    m_ui->comboBoxSDCard->clear();
    auto const mountedVolumes = QStorageInfo::mountedVolumes();
    for ( QStorageInfo const& storage : mountedVolumes) {
        if (storage.isReady() && storage.isValid()) {
            m_ui->comboBoxSDCard->addItem(storage.displayName() + " (" + storage.rootPath() + ")", storage.rootPath());
            qDebug() << "  Device:" << storage.device();
            qDebug() << "  Name:" << storage.name();
            qDebug() << "  Root Path:" << storage.rootPath();
            qDebug() << "  File System Type:" << storage.fileSystemType();
        }
    }

	auto lastSD = m_settings->value("LastSD").toString();
    if (!lastSD.isEmpty()) {
        int idx = m_ui->comboBoxSDCard->findData(lastSD);
        if (idx >= 0) {
            m_ui->comboBoxSDCard->setCurrentIndex(idx);
        }
	}
}

void MainWindow::displayContextMenu(QPoint const& point)
{
	QTableWidget* tree = m_ui->tableWidgetFSEQs;

	QTableWidgetItem* itemClicked = tree->itemAt(point);

	if (nullptr == itemClicked)
	{
		return;
	}
	QMenu menu(this);

	menu.addAction("Select All",
		[&]() {
            for (int row = 0; row < m_ui->tableWidgetFSEQs->rowCount(); ++row) {
                QTableWidgetItem* checkBoxItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::Enabled));
				checkBoxItem->setCheckState(Qt::Checked);
            }
		});

    menu.addAction("Select None",
        [&]() {
            for (int row = 0; row < m_ui->tableWidgetFSEQs->rowCount(); ++row) {
                QTableWidgetItem* checkBoxItem = m_ui->tableWidgetFSEQs->item(row, std::to_underlying(FSEQColumn::Enabled));
                checkBoxItem->setCheckState(Qt::Unchecked);
            }
        });

	QAction* selectedMenuItem = menu.exec(tree->mapToGlobal(point));
	if (nullptr == selectedMenuItem)
	{
		return;
	}
}

bool MainWindow::exportFSEQFile(std::string const& in_path, std::string const& out_path,
    int major_ver, int minor_ver, V2FSEQFile::CompressionType compressionType,
    std::vector<std::pair<uint32_t, uint32_t>> ranges, bool sparse, int compressionLevel ) {
    std::unique_ptr<FSEQFile> src(FSEQFile::openFSEQFile(in_path));
    if (nullptr == src) {
        spdlog::critical("Error opening input file: {}", in_path);
        return false;
    }
    uint32_t const ogNumber_of_Frames = src->getNumFrames();
    uint32_t const ogNum_Channels = src->getChannelCount();

    // ranges are 0-based {start, count}; clamp them to the source channel count
    std::vector<std::pair<uint32_t, uint32_t>> clamped;
    for (auto [start, count] : ranges) {
        if (start >= ogNum_Channels || count == 0) {
            spdlog::warn("Range start {} count {} is outside the {} channels in {}", start, count, ogNum_Channels, in_path);
            continue;
        }
        count = std::min(count, ogNum_Channels - start);
        clamped.emplace_back(start, count);
    }
    ranges = std::move(clamped);
    if (ranges.empty()) {
        ranges.emplace_back(0, ogNum_Channels);
    }
    uint32_t channelCount{ 0 };
    for (auto const& [start, count] : ranges) {
        channelCount += count;
    }

    std::unique_ptr<FSEQFile> dest(FSEQFile::createFSEQFile(out_path,
        major_ver,
        compressionType,
        compressionLevel));
    if (nullptr == dest) {
        spdlog::critical("Failed to create Dest FSEQ file: {}", out_path);
        return false;
    }
    dest->enableMinorVersionFeatures(minor_ver);

    // V2 sparse files keep the absolute channel numbers in the header and the
    // writer pulls each range out of a full-size frame buffer itself.
    bool const v2Sparse = (major_ver == 2 && sparse);

    // every frame is read in order, so let the reader decompress blocks ahead in parallel
    src->setReadPattern(FSEQFile::ReadPattern::Bulk);
    src->prepareRead(ranges);
    dest->initializeFromFSEQ(*src);
    if (v2Sparse) {
        V2FSEQFile* f = (V2FSEQFile*)dest.get();
        f->m_sparseRanges = ranges;
        // leave the channel count at the full size so writeHeader() does not
        // throw away ranges that start past channelCount
    } else {
        dest->setChannelCount(channelCount);
    }
    dest->writeHeader();

    std::vector<uint8_t> readBuf(ogNum_Channels, 0);
    std::vector<uint8_t> packedBuf(channelCount, 0);

    for (uint32_t frame = 0; frame < ogNumber_of_Frames; ++frame) {
        std::unique_ptr<FSEQFile::FrameData> data(src->getFrame(frame));
        if (!data) {
            spdlog::error("Failed to read frame {} of {}", frame, in_path);
            return false;
        }
        data->readFrame(readBuf.data(), ogNum_Channels);
        if (v2Sparse) {
            dest->addFrame(frame, readBuf.data());
        } else {
            uint8_t* destBuf = packedBuf.data();
            for (auto const& [start, count] : ranges) {
                memcpy(destBuf, readBuf.data() + start, count);
                destBuf += count;
            }
            dest->addFrame(frame, packedBuf.data());
        }
    }
    dest->finalize();
    return true;
}
