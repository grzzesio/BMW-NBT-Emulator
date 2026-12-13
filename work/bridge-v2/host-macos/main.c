#include "glh.h"
#include <stdio.h>
#include <signal.h>

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    glh_log_init();

    glh_channel *ch = NULL;
    int rc = glh_channel_open(&ch);
    if (rc != 0) {
        fflush(stderr);
        return rc;
    }
    rc = glh_render_session(ch);
    glh_channel_shutdown(ch);
    glh_render_release_dma();
    fflush(stderr);
    return rc;
}
