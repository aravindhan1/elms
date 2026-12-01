#include <stdio.h>
#include <math.h>

static double read_temp_c(void)
{
    FILE *fp = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (fp == NULL)
        return NAN;

    long milli;
    if (fscanf(fp, "%ld", &milli) != 1) {
        fclose(fp);
        return NAN;
    }
    fclose(fp);

    return (double)milli / 1000.0;
}

int main(void)
{
    double t = read_temp_c();

    if (isnan(t))
        printf("Temperature: unsupported\n");
    else
        printf("Temperature: %.1f C\n", t);
    return 0;
}