#ifndef CHANNEL_H
#define CHANNEL_H

#include <stddef.h>

typedef struct channel channel;

channel *channel_new(size_t capacity);
void channel_free(channel *ch);

int channel_send(channel *ch, void *value);
int channel_recv(channel *ch, void **out);
int channel_try_send(channel *ch, void *value);

void channel_close(channel *ch);
int channel_is_closed(const channel *ch);

#endif
