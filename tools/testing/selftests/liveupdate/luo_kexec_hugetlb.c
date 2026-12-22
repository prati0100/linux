// SPDX-License-Identifier: GPL-2.0-only

/*
 * A simple selftest to validate that a memfd backed by 1G HugeTLB pages is
 * preserved across a single kexec reboot.
 *
 * Needs two free 1G pages. Boot with "hugepagesz=1G hugepages=2".
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <libliveupdate.h>

#define HPAGE_SIZE (1UL << 30)
#define NR_HUGEPAGES 2
#define MEMFD_SIZE (NR_HUGEPAGES * HPAGE_SIZE)

#define TEST_SESSION_NAME "hugetlb-session"
#define TEST_MEMFD_TOKEN 0x1A

/* Constants for the state-tracking mechanism, specific to this test file. */
#define STATE_SESSION_NAME "kexec_hugetlb_state"
#define STATE_MEMFD_TOKEN 999

static void *map_memfd(int mfd)
{
	void *map;

	map = mmap(NULL, MEMFD_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
	if (map == MAP_FAILED)
		fail_exit("mmap");

	return map;
}

/* Stage 1: Executed before the kexec reboot. */
static void run_stage_1(int luo_fd)
{
	int session_fd, mfd, err;
	char *map;

	ksft_print_msg("[STAGE 1] Creating state file for next stage (2)...\n");
	create_state_file(luo_fd, STATE_SESSION_NAME, STATE_MEMFD_TOKEN, 2);

	ksft_print_msg("[STAGE 1] Creating and preserving HugeTLB memfd...\n");
	mfd = memfd_create("hugetlb", MFD_HUGETLB | MFD_HUGE_1GB);
	if (mfd < 0)
		ksft_exit_skip("1G pages are not supported\n");

	/* Mapping it writable also sets the file size. */
	map = map_memfd(mfd);

	/*
	 * Write the page offset to every base page so each base page has a
	 * different value.
	 */
	for (size_t off = 0; off < MEMFD_SIZE; off += getpagesize())
		*(size_t *)(map + off) = off;

	session_fd = luo_create_session(luo_fd, TEST_SESSION_NAME);
	if (session_fd < 0)
		fail_exit("luo_create_session for '%s'", TEST_SESSION_NAME);

	err = luo_session_preserve_fd(session_fd, mfd, TEST_MEMFD_TOKEN);
	if (err)
		fail_exit("luo_session_preserve_fd: %d", err);

	close(luo_fd);
	daemonize_and_wait();
}

/* Stage 2: Executed after the kexec reboot. */
static void run_stage_2(int luo_fd, int state_session_fd)
{
	int session_fd, mfd, stage;
	struct stat st;
	char *map;

	restore_and_read_stage(state_session_fd, STATE_MEMFD_TOKEN, &stage);
	if (stage != 2)
		fail_exit("Expected stage 2, but state file contains %d", stage);

	ksft_print_msg("[STAGE 2] Retrieving HugeTLB memfd...\n");
	session_fd = luo_retrieve_session(luo_fd, TEST_SESSION_NAME);
	if (session_fd < 0)
		fail_exit("luo_retrieve_session for '%s'", TEST_SESSION_NAME);

	mfd = luo_session_retrieve_fd(session_fd, TEST_MEMFD_TOKEN);
	if (mfd < 0)
		fail_exit("luo_session_retrieve_fd: %d", mfd);

	ksft_print_msg("[STAGE 2] Verifying size and contents...\n");

	if (fstat(mfd, &st))
		fail_exit("fstat");
	if (st.st_blksize != HPAGE_SIZE)
		fail_exit("memfd is not backed by 1G pages");
	if (st.st_size != MEMFD_SIZE)
		fail_exit("unexpected size %lld", (long long)st.st_size);

	map = map_memfd(mfd);
	for (size_t off = 0; off < MEMFD_SIZE; off += getpagesize()) {
		if (*(size_t *)(map + off) != off)
			fail_exit("data mismatch at offset %zu", off);
	}

	ksft_print_msg("[STAGE 2] Finalizing sessions...\n");
	if (luo_session_finish(session_fd) < 0)
		fail_exit("luo_session_finish for test session");
	if (luo_session_finish(state_session_fd) < 0)
		fail_exit("luo_session_finish for state session");

	ksft_print_msg("\n--- HUGETLB KEXEC TEST PASSED ---\n");
}

int main(int argc, char *argv[])
{
	return luo_test(argc, argv, STATE_SESSION_NAME,
			run_stage_1, run_stage_2);
}
