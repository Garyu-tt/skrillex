/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only syscall boundaries. No native input device is opened or injected.
 * Capability/state operations use the real libevdev library. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "replay_input_fixture.h"
#include <libevdev/libevdev.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

unsigned input_test_open_calls, input_test_poll_calls, input_test_last_wait;
int input_test_init_error, input_test_read_error, input_test_poll_error, input_test_poll_hup;
int input_test_fd[2] = {-1,-1};
static int pipes[2][2] = {{-1,-1},{-1,-1}};
static struct libevdev *native[2];
static struct input_event stream[2][600];
static unsigned lengths[2], positions[2];

int __wrap_open(const char *path, int flags, ...) {
    ++input_test_open_calls;
    assert(flags == (O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    unsigned index;
    if (!strcmp(path, TEST_INPUT0)) index=0;
    else if (!strcmp(path, TEST_INPUT1)) index=1;
    else { errno=ENOENT; return -1; }
    if (pipes[index][0]<0) {
        assert(pipe(pipes[index])==0);
        assert(fcntl(pipes[index][0],F_SETFL,O_NONBLOCK)==0);
    }
    input_test_fd[index]=fcntl(pipes[index][0],F_DUPFD_CLOEXEC,3);
    assert(input_test_fd[index]>=0);
    return input_test_fd[index];
}
int __wrap_libevdev_new_from_fd(int fd, struct libevdev **out) {
    if (input_test_init_error) return -input_test_init_error;
    unsigned i=fd==input_test_fd[0]?0:1; assert(fd==input_test_fd[i]);
    struct libevdev *n=libevdev_new(); assert(n);
    libevdev_set_name(n,i?"fixture gamepad":"fixture touchscreen");
    libevdev_set_id_bustype(n,i?BUS_VIRTUAL:BUS_HOST);
    libevdev_set_id_vendor(n,0x1234);libevdev_set_id_product(n,0x100+i);
    libevdev_set_id_version(n,1);
    assert(libevdev_enable_event_code(n,EV_KEY,i?BTN_SOUTH:BTN_TOUCH,NULL)==0);
    const struct input_absinfo x={.minimum=i?-32768:0,.maximum=i?32767:1000,.value=i?-17:40,.resolution=10};
    assert(libevdev_enable_event_code(n,EV_ABS,ABS_X,&x)==0);
    if(!i){
        const struct input_absinfo y={.maximum=800,.value=50,.resolution=12};
        assert(libevdev_enable_event_code(n,EV_ABS,ABS_Y,&y)==0);
        assert(libevdev_enable_property(n,INPUT_PROP_DIRECT)==0);
    }
    native[i]=n;*out=n;return 0;
}
int __wrap_libevdev_next_event(struct libevdev *n, unsigned flags, struct input_event *out) {
    unsigned i=n==native[0]?0:1;assert(n==native[i]);
    if(input_test_read_error)return -input_test_read_error;
    if(flags==LIBEVDEV_READ_FLAG_FORCE_SYNC){
        *out=(struct input_event){.type=EV_SYN,.code=SYN_DROPPED};
        return LIBEVDEV_READ_STATUS_SYNC;
    }
    if(flags==LIBEVDEV_READ_FLAG_SYNC)return -EAGAIN;
    assert(flags==LIBEVDEV_READ_FLAG_NORMAL);
    if(positions[i]==lengths[i])return -EAGAIN;
    *out=stream[i][positions[i]++];
    if(out->type!=EV_SYN)assert(libevdev_set_event_value(n,out->type,out->code,out->value)==0);
    return LIBEVDEV_READ_STATUS_SUCCESS;
}
int __wrap_poll(struct pollfd *fds,nfds_t count,int timeout) {
    ++input_test_poll_calls;input_test_last_wait=(unsigned)timeout;
    assert(count>=1&&count<=2&&timeout>0&&timeout<=10);
    for(unsigned i=0;i<count;++i){assert(fds[i].fd==input_test_fd[i]&&fds[i].events==POLLIN);fds[i].revents=0;}
    if(input_test_poll_error){errno=input_test_poll_error;return -1;}
    if(input_test_poll_hup){fds[0].revents=POLLHUP;return 1;}
    return 0;
}
void input_test_events(unsigned index,const struct input_event *events,unsigned count) {
    assert(index<2&&count<=600&&positions[index]==lengths[index]);
    memcpy(stream[index],events,count*sizeof(*events));lengths[index]=count;positions[index]=0;
}
void input_test_cleanup(void) {
    for(unsigned i=0;i<2;++i)for(unsigned j=0;j<2;++j)if(pipes[i][j]>=0){assert(close(pipes[i][j])==0);pipes[i][j]=-1;}
}
