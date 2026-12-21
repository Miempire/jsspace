#include "miniapp_policy.h"
#include <QCoreApplication>
#include <QDebug>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QUrl origin(QStringLiteral("https://jsspace.xyz:6443"));
    struct Case { const char *url; bool allowed; };
    const Case cases[] = {
        {"https://jsspace.xyz:6443/MiniApps", true},
        {"https://jsspace.xyz:6443/MiniApps/", true},
        {"https://jsspace.xyz:6443/MiniApps/Run/memory-match", true},
        {"https://jsspace.xyz:6443/MiniApps/Run/page-ab_12?mode=play", true},
        {"https://jsspace.xyz/MiniApps", false},
        {"http://jsspace.xyz:6443/MiniApps", false},
        {"https://evil.jsspace.xyz:6443/MiniApps", false},
        {"https://jsspace.xyz.evil.test:6443/MiniApps", false},
        {"https://user@jsspace.xyz:6443/MiniApps", false},
        {"https://jsspace.xyz:6443/Mine", false},
        {"https://jsspace.xyz:6443/api/miniapps/game/assets/index.html", false},
        {"https://jsspace.xyz:6443/MiniApps/Run/../Mine", false},
        {"https://jsspace.xyz:6443/MiniApps/Run/a%2Fb", false},
        {"javascript:alert(1)", false},
        {"file:///C:/Windows/test.html", false},
        {"data:text/html,test", false},
        {"about:blank", false},
    };
    int failed = 0;
    for (const auto &item : cases) {
        const bool actual = miniAppNavigationAllowed(origin, QUrl(QString::fromLatin1(item.url)));
        if (actual != item.allowed) {
            qCritical() << "Policy failed:" << item.url << "expected" << item.allowed;
            ++failed;
        }
    }
    if (!miniAppNavigationAllowed(QUrl(QStringLiteral("https://example.test")),
                                  QUrl(QStringLiteral("https://example.test:443/MiniApps")))) {
        ++failed;
    }
    qInfo() << "miniapp navigation policy:" << (failed ? "FAIL" : "PASS");
    return failed ? 1 : 0;
}
