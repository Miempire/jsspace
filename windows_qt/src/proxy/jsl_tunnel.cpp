#include "jsl_tunnel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr auto kKeyEnabled = "jsl/enabled";
constexpr auto kKeyServer  = "jsl/server";
constexpr auto kKeyPsk     = "jsl/psk";
constexpr auto kDefaultServer = "103.236.96.124:39520";

// 内置 PSK：XOR 混淆存放，避免明文出现在仓库与 jsl.conf 里。
// 想换密钥：改这里的数组即可（scripts/obfuscate_psk.py 可重新生成）。
const unsigned char kPskXor[] = {
        0x3C, 0x9D, 0x5E, 0xA7, 0x46, 0x85, 0x49, 0xB4, 0xA0, 0x77, 0x8E, 0x6D, 0x62, 0x97, 0x5F, 0xF6,
        0x18, 0xD7, 0x1B, 0xE6, 0xF7, 0x22, 0xDA, 0x3F, 0x62, 0x94, 0x0B, 0xA7, 0x18, 0xD9, 0x1B, 0xB7,
        0xF7, 0x71, 0x81, 0x6D, 0x6D, 0x9D, 0x5F, 0xF5, 0x48, 0xD3, 0x19, 0xE1, 0xF3, 0x22, 0xDA, 0x3D,
        0x6D, 0x93, 0x0D, 0xF1, 0x49, 0x80, 0x1D, 0xB4, 0xA3, 0x74, 0x8F, 0x3B, 0x3B, 0x97, 0x0A, 0xF2
};
const unsigned char kPskMask[] = {
    0x5A, 0xA5, 0x3C, 0xC3, 0x7E, 0xE1, 0x2D, 0xD2, 0x91, 0x44, 0xB8, 0x0F
};

QString builtinPsk()
{
    const int n = int(sizeof(kPskXor));
    const int m = int(sizeof(kPskMask));
    QByteArray raw(n, '\0');
    for (int i = 0; i < n; ++i) {
        raw[i] = char(kPskXor[i] ^ kPskMask[i % m]);
    }
    return QString::fromLatin1(raw);
}
} // namespace

JslTunnel::JslTunnel(QObject *parent)
    : QObject(parent)
{
    QSettings s;
    m_enabled = s.value(QString::fromLatin1(kKeyEnabled), false).toBool();
    m_server  = s.value(QString::fromLatin1(kKeyServer),
                        QString::fromLatin1(kDefaultServer)).toString();
    m_psk     = s.value(QString::fromLatin1(kKeyPsk)).toString();

    // 安装目录里随包分发的 jsl.conf 优先（CI 打包时生成，用户也可直接改这个文件）
    const QString bundled = QDir(QCoreApplication::applicationDirPath())
                                .filePath(QStringLiteral("jsl.conf"));
    QFile f(bundled);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&f);
        while (!ts.atEnd()) {
            const QString line = ts.readLine().trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
                continue;
            }
            const int eq = line.indexOf(QLatin1Char('='));
            if (eq <= 0) {
                continue;
            }
            const QString key = line.left(eq).trimmed();
            const QString val = line.mid(eq + 1).trimmed();
            if (key == QLatin1String("enabled")) {
                m_enabled = (val == QLatin1String("1") || val.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
            } else if (key == QLatin1String("server")) {
                m_server = val;
            } else if (key == QLatin1String("psk")) {
                m_psk = val;
            }
        }
        f.close();
    }

    // 配置文件没写 psk 就用内置（混淆过的）那串
    if (m_psk.trimmed().isEmpty()) {
        m_psk = builtinPsk();
    }
}

JslTunnel::~JslTunnel()
{
    stop();
}

JslTunnel &JslTunnel::instance()
{
    static JslTunnel tunnel;
    return tunnel;
}

QString JslTunnel::helperPath() const
{
    // jsl.exe 随客户端一起分发在安装目录
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("jsl.exe"));
}

QString JslTunnel::configPath() const
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("jsl-client.conf"));
}

bool JslTunnel::writeConfig(QString *error) const
{
    QFile f(configPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if (error) *error = f.errorString();
        return false;
    }
    QTextStream ts(&f);
    ts << "listen=127.0.0.1:" << proxyPort() << "\n";
    ts << "server=" << m_server << "\n";
    ts << "target=127.0.0.1:80\n";
    ts << "pad-max=96\n";
    ts << "psk=" << m_psk << "\n";
    ts.flush();
    f.close();
    return true;
}

void JslTunnel::configure(bool enabled, const QString &server, const QString &psk)
{
    m_enabled = enabled;
    m_server = server.trimmed();
    m_psk = psk.trimmed();

    QSettings s;
    s.setValue(QString::fromLatin1(kKeyEnabled), m_enabled);
    s.setValue(QString::fromLatin1(kKeyServer), m_server);
    s.setValue(QString::fromLatin1(kKeyPsk), m_psk);
}

bool JslTunnel::start()
{
    if (!m_enabled) {
        return true; // 没开就是直连，视为成功
    }
    if (m_running && m_proc && m_proc->state() != QProcess::NotRunning) {
        return true;
    }
    if (m_psk.size() < 32) {
        emit errorOccurred(QStringLiteral("私有协议：PSK 未配置"));
        return false;
    }
    if (m_server.isEmpty()) {
        emit errorOccurred(QStringLiteral("私有协议：服务器地址为空"));
        return false;
    }
    if (!QFileInfo::exists(helperPath())) {
        emit errorOccurred(QStringLiteral("私有协议：缺少 jsl.exe"));
        return false;
    }

    QString err;
    if (!writeConfig(&err)) {
        emit errorOccurred(QStringLiteral("私有协议：写入配置失败 %1").arg(err));
        return false;
    }

    if (m_proc) {
        m_proc->deleteLater();
    }
    m_proc = new QProcess(this);
    m_proc->setProgram(helperPath());
    m_proc->setArguments({QStringLiteral("proxy"),
                          QStringLiteral("--config"), configPath()});
#ifdef Q_OS_WIN
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW; // 不留黑框
    });
#endif
    m_proc->start();
    if (!m_proc->waitForStarted(3000)) {
        emit errorOccurred(QStringLiteral("私有协议：jsl.exe 启动失败"));
        return false;
    }

    m_running = true;
    emit stateChanged(true);
    return true;
}

void JslTunnel::applyTo(QNetworkAccessManager *nam)
{
    if (!nam) {
        return;
    }
    for (const auto &p : m_nams) {
        if (p.data() == nam) {
            applyProxy(nam);
            return;
        }
    }
    m_nams.append(QPointer<QNetworkAccessManager>(nam));
    applyProxy(nam);
}

void JslTunnel::reapply()
{
    for (const auto &p : m_nams) {
        if (p) {
            applyProxy(p.data());
        }
    }
}

void JslTunnel::applyProxy(QNetworkAccessManager *nam)
{
    if (!nam) {
        return;
    }
    if (isEnabled()) {
        QNetworkProxy proxy;
        proxy.setType(QNetworkProxy::HttpProxy);
        proxy.setHostName(QStringLiteral("127.0.0.1"));
        proxy.setPort(proxyPort());
        nam->setProxy(proxy);
    } else {
        nam->setProxy(QNetworkProxy());
    }
}

void JslTunnel::stop()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(1500)) {
            m_proc->kill();
            m_proc->waitForFinished(500);
        }
    }
    if (m_running) {
        m_running = false;
        emit stateChanged(false);
    }
}
