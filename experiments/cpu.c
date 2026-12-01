#include <stdio.h>
#include <unistd.h>

typedef struct {
    unsigned long long idle; // Idle + iowait
    unsigned long long total; // sun of all states
} cpu_times_t;

static int read_cpu_times(cpu_times_t *out){
    FILE *fp = fopen("/proc/stat", "r");
    if (fp == NULL){
        return -1;
    }

    char line[256];
    
    if (fgets(line, sizeof(line), fp) == NULL){
	    fclose(fp);
	    return -1;
    }

    fclose(fp);

    unsigned long long user, nice, sys, idle, iowait, irq, softirq, steal;
    int n = sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", 
                &user, &nice, &sys, &idle, &iowait, &irq, &softirq, &steal);
    
    if (n != 8){
        return -1;
    }

    out->idle = idle + iowait;
    out->total = user + nice + sys + idle + iowait + irq + softirq + steal;
    return 0;
}

int main(void){
    cpu_times_t a, b;
    //First read
    if (read_cpu_times(&a) != 0){
        fprintf(stderr, "Failed to read CPU times\n");
        return 1;
    }

    sleep(1);
    //Second read
    if (read_cpu_times(&b) != 0){
        fprintf(stderr, "Failed to read CPU times\n");
        return 1;
    }

    unsigned long long d_total = b.total - a.total;
    unsigned long long d_idle = b.idle - a.idle;

    if (d_total == 0){
        fprintf(stderr, "No time elapsed\n");
        return 1;
    }

    double usage = (double)(d_total - d_idle) * 100.0 / (double)d_total;
    printf("CPU usage: %.1f%%\n", usage);

    // printf("a.total=%llu b.total=%llu a.idle=%llu b.idle=%llu\n", 
    //                             a.total, b.total, a.idle, b.idle);
    // printf("d_total=%llu d_idle=%llu\n", d_total, d_idle);
 
    return 0;
}
