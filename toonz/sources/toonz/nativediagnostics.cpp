#include "nativediagnostics.h"
#include "toonzqt/tmessageviewer.h"
#include "tlogger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QVector>
#include <algorithm>
#include <cstdio>

namespace {
QMutex handlerMutex;
std::weak_ptr<NativeDiagnostic::Writer> handlerWriter;
QtMessageHandler previousHandler = nullptr;
thread_local bool inDiagnosticHandler = false;

// What a record may not carry of the person: the home folder and the login name.
struct PrivateText {
  QStringList paths;
  // One pattern per login name, each matching the name as a whole word.
  QVector<QRegularExpression> names;
};
PrivateText handlerPrivate;

// The login names this session is known by: the environment's, and the home folder's name.
PrivateText privateTextOf(const QStringList &paths, const QStringList &loginNames) {
  PrivateText result;
  result.paths = paths;
  QStringList seen;
  for (const QString &name : loginNames) {
    // A name of fewer than three characters would hide too much of every line.
    if (name.toUcs4().size() < 3 || seen.contains(name, Qt::CaseInsensitive)) continue;
    seen.append(name);
    // A word inside brackets is one of the redactor's own labels, such as [home].
    result.names.append(QRegularExpression(
        QStringLiteral("(?<![\\p{L}\\p{N}_\\[])") + QRegularExpression::escape(name) +
            QStringLiteral("(?![\\p{L}\\p{N}_\\]])"),
        QRegularExpression::CaseInsensitiveOption |
            QRegularExpression::UseUnicodePropertiesOption));
  }
  return result;
}

QString redactPaths(QString text, const PrivateText &privateText) {
  // Preserve useful diagnostic text while avoiding the user's home prefix.
  // Arbitrary message contents are not treated as safe for public submission.
  for (const QString &entry : privateText.paths) {
    const QString path = QDir::cleanPath(QDir::fromNativeSeparators(entry));
    // A root home directory (a service account or a container) is no private
    // prefix: replacing it would replace every separator of every path.
    if (entry.isEmpty() || QDir(path).isRoot()) continue;
    text.replace(path, "[local]", Qt::CaseInsensitive);
    text.replace(QDir::toNativeSeparators(path), "[local]", Qt::CaseInsensitive);
  }
  for (const QRegularExpression &name : privateText.names) text.replace(name, "[user]");
  return text;
}

NativeDiagnostic::Severity qtSeverity(QtMsgType type) {
  switch (type) {
  case QtDebugMsg: return NativeDiagnostic::Severity::Debug;
  case QtInfoMsg: return NativeDiagnostic::Severity::Info;
  case QtWarningMsg: return NativeDiagnostic::Severity::Warning;
  case QtCriticalMsg:
  case QtFatalMsg: return NativeDiagnostic::Severity::Error;
  }
  return NativeDiagnostic::Severity::Info;
}

void diagnosticMessageHandler(QtMsgType type, const QMessageLogContext &context,
                              const QString &message) {
  if (inDiagnosticHandler) {
    // No logging calls here: a previous handler or a failing sink may itself
    // issue a Qt diagnostic. Preserve stderr without recursing into adapters.
    const QByteArray bytes = message.toLocal8Bit();
    std::fprintf(stderr, "%s\n", bytes.constData());
    return;
  }
  inDiagnosticHandler = true;
  std::shared_ptr<NativeDiagnostic::Writer> writer;
  QtMessageHandler previous;
  PrivateText privateText;
  {
    QMutexLocker guard(&handlerMutex);
    writer = handlerWriter.lock();
    previous = previousHandler;
    privateText = handlerPrivate;
  }
  try {
    if (writer) {
      NativeDiagnostic::Record record;
      record.severity = qtSeverity(type);
      record.source = QStringLiteral("Qt");
      record.text = redactPaths(message, privateText);
      writer->append(record);
    }
  } catch (...) {
    // A diagnostic must never throw into the caller or affect normal startup.
  }
  if (previous && previous != diagnosticMessageHandler) {
    previous(type, context, message);
  } else {
    const QByteArray bytes = qFormatLogMessage(type, context, message).toLocal8Bit();
    std::fprintf(stderr, "%s\n", bytes.constData());
  }
  inDiagnosticHandler = false;
}
}  // namespace

NativeDiagnostics *NativeDiagnostics::instance() {
  static NativeDiagnostics *service = new NativeDiagnostics(qApp);
  return service;
}

NativeDiagnostics::NativeDiagnostics(QObject *parent)
    : QObject(parent), m_writer(std::make_shared<NativeDiagnostic::Writer>()),
      m_statusTimer(new QTimer(this)) {
  m_statusTimer->setInterval(500);
  connect(m_statusTimer, &QTimer::timeout, this, &NativeDiagnostics::statusChanged);
  if (qApp) connect(qApp, &QCoreApplication::aboutToQuit, this,
                    &NativeDiagnostics::shutdown);
}

NativeDiagnostics::~NativeDiagnostics() { shutdown(); }

void NativeDiagnostics::initialize(const QString &settingsFile,
                                   const QString &logDirectory) {
  if (m_initialized || m_stopped) return;
  m_initialized = true;
  m_settings.reset(new QSettings(settingsFile, QSettings::IniFormat));
  const QString localData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  m_directory = logDirectory.isEmpty()
      ? (localData.isEmpty() ? QString() : localData + "/diagnostics")
      : logDirectory;
  m_privatePaths = QStringList{QDir::homePath()};
  m_loginNames = QStringList{qEnvironmentVariable("USER"), qEnvironmentVariable("USERNAME"),
                             qEnvironmentVariable("LOGNAME"),
                             QFileInfo(QDir::homePath()).fileName()};
  const PrivateText privateText = privateTextOf(m_privatePaths, m_loginNames);
  m_historyLimit = std::max(100, std::min(10000,
      m_settings->value("Diagnostics/HistoryLimit", 1000).toInt()));
  m_minimumSeverity = std::max(0, std::min(3,
      m_settings->value("Diagnostics/MinimumSeverity", 1).toInt()));
  m_writer->setMinimumSeverity(NativeDiagnostic::Severity(m_minimumSeverity));
  auto *repository = TMessageRepository::instance();
  repository->setHistoryLimit(m_historyLimit);
  connect(repository, &TMessageRepository::recordAdded, this,
          [this, privateText](quint64, const QDateTime &timestamp, int severity, const QString &text) {
    if (!m_enabled || m_stopped) return;
    NativeDiagnostic::Record record;
    record.timestamp = timestamp;
    record.severity = severity == DVGui::CRITICAL ? NativeDiagnostic::Severity::Error
        : severity == DVGui::WARNING ? NativeDiagnostic::Severity::Warning
                                    : NativeDiagnostic::Severity::Info;
    record.source = QStringLiteral("Application");
    record.text = redactPaths(text, privateText);
    m_writer->append(record);
  });
  const std::weak_ptr<NativeDiagnostic::Writer> writer = m_writer;
  TLogger::instance()->setDiagnosticSink([writer, privateText](const TLogger::Message &message) {
    if (const auto target = writer.lock()) {
      NativeDiagnostic::Record record;
      record.severity = NativeDiagnostic::Severity(int(message.getType()) - 1);
      record.source = QStringLiteral("Native");
      record.text = redactPaths(QString::fromStdString(message.getText()), privateText);
      target->append(record);
    }
  });
  setEnabled(m_settings->value("Diagnostics/Enabled", false).toBool());
  m_statusTimer->start();
}

void NativeDiagnostics::saveSettings() {
  if (!m_settings) return;
  m_settings->setValue("Diagnostics/Enabled", m_enabled);
  m_settings->setValue("Diagnostics/MinimumSeverity", m_minimumSeverity);
  m_settings->setValue("Diagnostics/HistoryLimit", m_historyLimit);
  m_settings->sync();
}

void NativeDiagnostics::setEnabled(bool enabled) {
  if (!m_initialized || m_stopped) return;
  m_enabled = enabled;
  updateQtHandler(enabled);
  if (enabled) m_writer->enable(m_directory);
  else m_writer->disable();
  saveSettings();
  emit settingsChanged();
  emit statusChanged();
}

void NativeDiagnostics::setMinimumSeverity(int severity) {
  m_minimumSeverity = std::max(0, std::min(3, severity));
  m_writer->setMinimumSeverity(NativeDiagnostic::Severity(m_minimumSeverity));
  saveSettings();
  emit settingsChanged();
}

void NativeDiagnostics::setHistoryLimit(int limit) {
  m_historyLimit = std::max(100, std::min(10000, limit));
  TMessageRepository::instance()->setHistoryLimit(m_historyLimit);
  saveSettings();
  emit settingsChanged();
}

void NativeDiagnostics::deleteSavedLogs() {
  if (!m_stopped && m_initialized) m_writer->removeSavedLogs(m_directory);
}

NativeDiagnostic::Status NativeDiagnostics::status() const { return m_writer->status(); }

void NativeDiagnostics::updateQtHandler(bool install) {
  if (install == m_handlerInstalled) return;
  QMutexLocker guard(&handlerMutex);
  if (install) {
    handlerWriter = m_writer;
    handlerPrivate = privateTextOf(m_privatePaths, m_loginNames);
    previousHandler = qInstallMessageHandler(diagnosticMessageHandler);
  } else {
    // Do not overwrite a handler installed after ours by another subsystem.
    QtMessageHandler current = qInstallMessageHandler(previousHandler);
    if (current != diagnosticMessageHandler) qInstallMessageHandler(current);
    handlerWriter.reset();
    handlerPrivate = PrivateText();
  }
  m_handlerInstalled = install;
}

void NativeDiagnostics::shutdown() {
  if (m_stopped) return;
  m_stopped = true;
  m_statusTimer->stop();
  updateQtHandler(false);
  if (m_initialized) TLogger::instance()->setDiagnosticSink({});
  m_writer->shutdown();
}
