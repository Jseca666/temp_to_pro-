#ifndef RAWINPUTSERVICE_H
#define RAWINPUTSERVICE_H

#include <functional>
#include <memory>

#include <QPointF>

class RawInputService
{
public:
    using DeltaSink = std::function<void(const QPointF &delta)>;

    RawInputService();
    ~RawInputService();

    RawInputService(const RawInputService &) = delete;
    RawInputService &operator=(const RawInputService &) = delete;

    void setDeltaSink(DeltaSink sink);
    bool start();
    void stop();
    bool isRunning() const;

private:
    struct Worker;
    std::unique_ptr<Worker> m_worker;
};

#endif // RAWINPUTSERVICE_H
