#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

int main(void){
	char buf[128]; //stores thte content read form /proc/uptime
	int fd = open("/proc/uptime", O_RDONLY);
	
	if (fd < 0){
		perror("open");
		return 1;
	}

	ssize_t n = read(fd, buf, sizeof(buf) - 1);

	if (n<0){
		perror("read");
		close(fd);
		return 1;
	}

	buf[n] = '\0'; //C string should be end with null character

	close(fd);

	printf("Raw contents: %s", buf);

	return 0;
}


