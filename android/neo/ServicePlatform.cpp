// SPDX-License-Identifier: MPL-2.0
// A bound Android service has no Activity, display surface or window delegate.
// Keep QApplication for the shared models and icon rendering, but dispatch only
// Unix socket/timer events and render any backing stores in memory.
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>
#include <QPluginLoader>

namespace {
class ServiceScreen final : public QPlatformScreen {
public:
    QRect geometry() const override { return {0, 0, 1024, 768}; }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_ARGB32_Premultiplied; }
};

class ServiceBackingStore final : public QPlatformBackingStore {
    QImage image;
public:
    using QPlatformBackingStore::QPlatformBackingStore;
    QPaintDevice* paintDevice() override { return &image; }
    void resize(const QSize& size, const QRegion&) override {
        image = QImage(size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
    }
    void flush(QWindow*, const QRegion&, const QPoint&) override {}
};

class ServiceIntegration final : public QPlatformIntegration {
    ServiceScreen* screen = new ServiceScreen;
    mutable QFreeTypeFontDatabase fonts;
public:
    ServiceIntegration() { QWindowSystemInterface::handleScreenAdded(screen, true); }
    ~ServiceIntegration() override { QWindowSystemInterface::handleScreenRemoved(screen); }
    QPlatformFontDatabase* fontDatabase() const override { return &fonts; }
    QPlatformWindow* createPlatformWindow(QWindow* window) const override { return new QPlatformWindow(window); }
    QPlatformBackingStore* createPlatformBackingStore(QWindow* window) const override { return new ServiceBackingStore(window); }
    QAbstractEventDispatcher* createEventDispatcher() const override { return createUnixEventDispatcher(); }
};
}

class LunaServicePlugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "service.json")
public:
    QPlatformIntegration* create(const QString& key, const QStringList&) override {
        return key == "lunaservice" ? new ServiceIntegration : nullptr;
    }
};

Q_IMPORT_PLUGIN(LunaServicePlugin)
#include "ServicePlatform.moc"
