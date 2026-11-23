#include <stdio.h>

int main(void){
    FILE *fp = fopen("/proc/meminfo","r");
    if(fp == NULL){
        perror("fopen");
        return 1;
    }

    char line[256];
    unsigned long mem_total = 0, mem_available = 0;
    int found = 0;          //tracks wether both required values were found

    while (fgets(line, sizeof(line), fp) != NULL){
        if(sscanf(line, "MemTotal: %lu kB", &mem_total) == 1)
            found |= 1;
        else if (sscanf(line,"MemAvailable: %lu kB", &mem_available) == 1)
            found |= 2;
    }

    fclose(fp);

    if (found !=3 ){
        fprintf(stderr, "meminfo: required feild not found\n");
        return 1;
    }

    double used_pct = (double)(mem_total - mem_available)*100.0/ (double)mem_total;
    
    printf("Total:     %lu MB\n", mem_total / 1024);
    printf("Available: %lu MB\n", mem_available / 1024);
    printf("Used:      %.1f %%\n", used_pct);
    return 0; 
}
