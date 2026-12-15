#include <utility>
#include "server/net/session.h"
#include "server/net/frame_publisher.h"

void beamedge::net::FramePublisher::SetSession(const std::shared_ptr<Session> &session)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    this->session_ = session;
}

void beamedge::net::FramePublisher::ResetSession(Session *expected)
{
    std::lock_guard<std::mutex> lock(this->mut_);
    if (expected == nullptr || this->session_.lock().get() == expected)
        this->session_.reset();
}

bool beamedge::net::FramePublisher::HasSession() const
{
    std::lock_guard<std::mutex> lock(this->mut_);
    return !this->session_.expired();
}

void beamedge::net::FramePublisher::Publish(OutFrame frame)
{
    std::shared_ptr<Session> session;
    {
        std::lock_guard<std::mutex> lock(this->mut_);
        session = this->session_.lock();
    }
    if (session)
        session->EnqueueData(std::move(frame));
}
