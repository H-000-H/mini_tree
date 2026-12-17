#include "led-thread.hh"

namespace app
{

namespace
{
LedThread* s_led_instance = nullptr;
} // namespace

LedThread::LedThread()
{
	(void)led_system_init();
}

LedThread::LedThread(const Config& cfg)
	: config_(cfg)
{
	(void)led_system_init();
}

bool LedThread::led_system_init()
{
	s_led_instance = this;
	bool ok = false;
	if (!config_.label.empty())
		ok = led_.init({.label = config_.label, .value = config_.value});

	if (!config_.iwdg_label.empty()) {
		char buf[16]{};
		const auto n = config_.iwdg_label.size() < 15U ? config_.iwdg_label.size() : 15U;
		for (std::size_t i = 0; i < n; ++i)
			buf[i] = config_.iwdg_label[i];
		iwdg_ = device_find_by_label(buf);
		if (!IS_ERR_OR_NULL(iwdg_) && device_open(iwdg_, 0) == MINI_OK)
			iwdg_open_ = true;
	}
	return ok;
}

void LedThread::task_entry(x_task* task)
{
	if (s_led_instance != nullptr && task != nullptr)
		s_led_instance->thread(task);
}

void LedThread::thread(x_task* task)
{
	PT_BEGIN(task);

	if (!led_.is_open()) {
		xscheduler_task_remove(task);
		return;
	}

	for (;;) {
		(void)led_.toggle();
		if (iwdg_open_)
			(void)device_ioctl(iwdg_, IWDG_CMD_FEED, nullptr, 0U, 0U);
		PT_DELAY(task, config_.delay_ms);
	}

	PT_END(task);
}

x_task* LedThread::task_tcb() noexcept
{
	return &task_;
}

const char* LedThread::task_name() const noexcept
{
	return task_name_;
}

} // namespace app
