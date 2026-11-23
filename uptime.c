#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

int main(void){
	char buf[128]; //stores thte content read form /proc/uptime
	int fd = open("/proc/uptime", O_RDONLY);
	double up_sec, idle_sec;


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
	
	if (sscanf(buf, "%lf %lf", &up_sec, &idle_sec) != 2){
		fprintf(stderr, "parse error: %s\n", buf);
		return 1;
	}

	close(fd);

	unsigned long total = (unsigned long)up_sec;
	unsigned long hours = total / 3600;
	unsigned long mins  = (total % 3600) / 60;
	unsigned long secs  = total % 60;

	printf("Uptime: %luh %lum %lus\n", hours, mins, secs);
	//printf("Raw contents: %s", buf);

	return 0;
}


