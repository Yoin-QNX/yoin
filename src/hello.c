#include <stdio.h>
#include <sys/neutrino.h>

int main(void)
{
    int channel = ChannelCreate(_NTO_CHF_PRIVATE);
    if (channel == -1) {
        perror("ChannelCreate");
        return 1;
    }
    if (ChannelDestroy(channel) == -1) {
        perror("ChannelDestroy");
        return 1;
    }
    puts("Hello from QNX! Created and destroyed a private IPC channel.");
    return 0;
}
