/*
 * HG8310 auto watchdog-keepalive.
 *
 * boot83 proved: UART RX activity resets the vendor 27.4s reset timer
 * (shell survived 370+s with 4s RX keepalive; pure listen dies at
 * StartCode+27.4s).  This daemon generates RX activity autonomously:
 * set 8250 MCR LOOP (TX internally loops back to RX), then emit a NUL
 * byte every 2s.  If the vendor timer watches the RX FIFO/IP-internal
 * path this keeps the box alive forever; if it watches the pad pin
 * only, this is a no-op and the fallback is a hardware TX-RX jumper.
 *
 * Side effect of LOOP: kernel console TX no longer reaches the wire
 * (log only visible in /proc/kmsg).  Kept behind env flag WD_KEEP_MODE:
 *   WD_KEEP_MODE=loop  (default) loopback, self-sufficient
 *   WD_KEEP_MODE=tx    plain TX on the wire every 2s (for hw jumper
 *                      setups: TX->RX jumper turns any TX into RX edge)
 */
#include <fcntl.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdlib.h>

int main(void)
{
	int fd = open("/dev/ttyS1", O_RDWR | O_NOCTTY);
	const char *mode = getenv("WD_KEEP_MODE");
	int loop = 1; /* default: loopback */

	if (fd < 0)
		return 1;
	if (mode && mode[0] == 't')
		loop = 0;

	for (;;) {
		unsigned char nul = 0;
		int mctrl = 0;

		if (loop) {
			ioctl(fd, TIOCMGET, &mctrl);
			mctrl |= TIOCM_LOOP;
			ioctl(fd, TIOCMSET, &mctrl);
		}
		(void)write(fd, &nul, 1);
		sleep(2);
	}
	return 0;
}
