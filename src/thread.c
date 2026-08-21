// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (c) 2023 Dorian Stoll
 *
 * Linux driver for Intel Precise Touch & Stylus
 */

#include <linux/completion.h>
#include <linux/err.h>
#include <linux/kthread.h>
#include <linux/mutex.h>
#include <linux/sched/task.h>

#include "thread.h"

/**
 * ipts_thread_runner() - The function that is passed to kthread as the thread function.
 *
 * The data pointer of kthread will be set to the &struct ipts_thread instance, so this function
 * will get the actual thread function from there and call it.
 *
 * Once the actual thread function has exited, this function will trigger the completion object
 * so that the thread can be cleaned up using kthread_stop(). Because the thread function
 * returns on its own, the task_struct is only guaranteed to still be there because
 * ipts_thread_start() holds a reference to it.
 */
static int ipts_thread_runner(void *data)
{
	int ret = 0;
	struct ipts_thread *thread = data;

	ret = thread->threadfn(thread);
	complete_all(&thread->done);

	return ret;
}

bool ipts_thread_should_stop(struct ipts_thread *thread)
{
	return READ_ONCE(thread->should_stop);
}

int ipts_thread_start(struct ipts_thread *thread, int (*threadfn)(struct ipts_thread *thread),
		      void *data, const char *name)
{
	struct task_struct *task = NULL;

	init_completion(&thread->done);

	thread->data = data;
	thread->should_stop = false;
	thread->threadfn = threadfn;

	task = kthread_create(ipts_thread_runner, thread, name);
	if (IS_ERR(task)) {
		/*
		 * Do not leave an error pointer behind: ipts_thread_stop() only checks for
		 * NULL, and would pass it on to kthread_stop().
		 */
		thread->thread = NULL;
		return PTR_ERR(task);
	}

	/*
	 * ipts_thread_runner() completes &thread->done and then returns, so the kthread can
	 * exit and have its task_struct freed before ipts_thread_stop() gets to call
	 * kthread_stop() on it. Hold a reference so that the task stays valid until then, as
	 * kthread_stop() requires of a thread function that may exit on its own.
	 */
	get_task_struct(task);
	thread->thread = task;

	wake_up_process(task);

	return 0;
}

int ipts_thread_stop(struct ipts_thread *thread)
{
	int ret = 0;

	if (!thread->thread)
		return 0;

	WRITE_ONCE(thread->should_stop, true);

	/*
	 * Make sure that the write has gone through before waiting.
	 */
	wmb();

	wait_for_completion(&thread->done);
	ret = kthread_stop_put(thread->thread);

	thread->thread = NULL;
	thread->data = NULL;
	thread->threadfn = NULL;

	return ret;
}
