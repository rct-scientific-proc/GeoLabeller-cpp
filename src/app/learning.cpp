#include "app/learning.h"

namespace geolabeller::app {

Learning::~Learning() {
    // A load cannot be stopped part way: it is waited for.
    task_.reset();
}

void Learning::probe() {
    if (net_ || why_not_ || task_) return;
    task_ = std::make_unique<learn::LearnTask<Loaded>>(
        [](const LearnProgress&, const LearnStop&) {
            Loaded loaded;
            std::string error;
            std::unique_ptr<learn::Backbone> made =
                learn::Backbone::load(learn::default_model_path(), &error);
            if (made) {
                loaded.net = std::move(made);
            } else {
                loaded.why = "Learning needs the model that comes with "
                             "GeoLabeller, and it could not be loaded: " +
                             error;
            }
            return loaded;
        });
}

void Learning::poll() {
    if (!task_ || !task_->finished()) return;
    task_->wait();
    if (task_->result() && task_->result()->net) {
        net_ = std::move(task_->result()->net);
    } else if (task_->result()) {
        why_not_ = task_->result()->why;
    } else {
        why_not_ = "Learning needs the model that comes with GeoLabeller, and "
                   "it could not be loaded: " +
                   task_->failure();
    }
    task_.reset();
}

std::string Learning::text() const {
    if (why_not_) return *why_not_;
    if (net_) return "ResNet18 on the CPU (ONNX Runtime " + learn::runtime_version() + ")";
    return "Loading the model...";
}

std::optional<std::string> Learning::why_not() const { return why_not_; }

}  // namespace geolabeller::app
