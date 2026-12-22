// Export the unaltered light artwork at the three manifest sizes.
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QSize>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 3) return 2;
    const QImage icon(args[1]);
    const QDir assets(args[2]);
    if (icon.size() != QSize(1024, 1024) || !icon.hasAlphaChannel()) return 1;
    for (const int size : {44, 50, 150}) {
        const auto output = assets.filePath(QStringLiteral("Logo%1.png").arg(size));
        if (!icon.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(output))
            return 1;
    }
    return 0;
}
