#include "store_consent.hpp"
#include "about/about_info.hpp"
#include <QEventLoop>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>

StoreConsent requestStoreConsent(QSettings& settings, bool packageCheck) {
    // Consent belongs to this user and application, never to machine-wide defaults.
    const QString key = QStringLiteral("MicrosoftStore/financialDataConsent");
    const QString revision = QStringLiteral("local-storage-v1");
    settings.setFallbacksEnabled(false);
    if (!packageCheck && settings.value(key).toString() == revision && settings.status() == QSettings::NoError)
        return StoreConsent::granted;

    const QString policy = AboutInfo().privacyPolicy();
    if (policy.trimmed().isEmpty()) return StoreConsent::unavailable;

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"privacyPolicy", policy}});
    engine.load(QUrl(QStringLiteral("qrc:/ispentit/StoreConsent.qml")));
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    if (!window) return StoreConsent::unavailable;
    if (packageCheck) return StoreConsent::packageChecked;

    // This is the only window until consent succeeds. Its close button means Quit.
    const bool quitOnClose = QGuiApplication::quitOnLastWindowClosed();
    QGuiApplication::setQuitOnLastWindowClosed(false);
    const auto restore = qScopeGuard([quitOnClose] { QGuiApplication::setQuitOnLastWindowClosed(quitOnClose); });
    QEventLoop loop;
    QObject::connect(window, &QWindow::visibleChanged, &loop, [&loop](bool visible) {
        if (!visible) loop.quit();
    });
    window->show();
    if (window->isVisible()) loop.exec();
    if (!window->property("agreed").toBool()) return StoreConsent::declined;

    settings.setValue(key, revision);
    settings.sync();
    if (settings.status() != QSettings::NoError) return StoreConsent::saveFailed;
    return StoreConsent::granted;
}
