#pragma once

#include <QObject>
#include <memory>

class QWindow;
class HdrWindow;

class HdrPreview final : public QObject {
    Q_OBJECT
public:
    HdrPreview();
    ~HdrPreview() override;
    Q_INVOKABLE void open(QWindow *owner);
    void refresh();
signals:
    void unavailable(const QString &reason);
    void presented(const QString &screen, const QString &transfer, int bits);
private:
    std::unique_ptr<HdrWindow> window;
};
