/*
 * wal.c - O log (write-ahead log) com group commit.
 *
 * Implemente todas as funções deste arquivo.
 *
 * VOCÊ DEVE ALTERAR ESTE ARQUIVO.
 */

#include <stdlib.h>
#include <string.h>
#include "wal.h"

void wal_init(wal_t *self, disk_t *disk)
{
    self->disk = disk;
    self->capacity = config.buffer_size;
    self->buffer = calloc(self->capacity, sizeof(log_record_t));
    if (self->buffer == NULL)
        exit(1);
    self->head = 0;
    self->count = 0;
    self->next_lsn = 0;
    self->stopping = 0;
    pthread_mutex_init(&self->mutex, NULL);
    pthread_cond_init(&self->cond_not_full, NULL);
    pthread_cond_init(&self->cond_not_empty, NULL);
    pthread_cond_init(&self->cond_durable, NULL);

    plog("[wal] Initialized\n");
}

void wal_finalize(wal_t *self)
{
    pthread_cond_destroy(&self->cond_durable);
    pthread_cond_destroy(&self->cond_not_empty);
    pthread_cond_destroy(&self->cond_not_full);
    pthread_mutex_destroy(&self->mutex);
    free(self->buffer);

    plog("[wal] Finalized\n");
}

long wal_append(wal_t *self, const char *from, const char *to, int amount)
{
    pthread_mutex_lock(&self->mutex);
    while (self->count == self->capacity && !self->stopping)
        pthread_cond_wait(&self->cond_not_full, &self->mutex);

    if (self->stopping) {
        pthread_mutex_unlock(&self->mutex);
        return -1;
    }

    unsigned int tail = (self->head + self->count) % self->capacity;
    long lsn = self->next_lsn++;
    self->buffer[tail].lsn = lsn;
    strncpy(self->buffer[tail].from, from, KEY_LEN - 1);
    self->buffer[tail].from[KEY_LEN - 1] = '\0';
    strncpy(self->buffer[tail].to, to, KEY_LEN - 1);
    self->buffer[tail].to[KEY_LEN - 1] = '\0';
    self->buffer[tail].amount = amount;
    self->count++;

    pthread_cond_signal(&self->cond_not_empty);
    pthread_mutex_unlock(&self->mutex);
    return lsn;
}

void wal_wait_durable(wal_t *self, long lsn)
{
    while (disk_durable_lsn(self->disk) < lsn) {
        pthread_mutex_lock(&self->mutex);
        if (disk_durable_lsn(self->disk) >= lsn) {
            pthread_mutex_unlock(&self->mutex);
            break;
        }
        pthread_cond_wait(&self->cond_durable, &self->mutex);
        pthread_mutex_unlock(&self->mutex);
    }
}

void wal_stop(wal_t *self)
{
    pthread_mutex_lock(&self->mutex);
    self->stopping = 1;
    pthread_cond_broadcast(&self->cond_not_empty);
    pthread_cond_broadcast(&self->cond_not_full);
    pthread_mutex_unlock(&self->mutex);
}

void * wal_writer_run(void *arg)
{
    wal_t *self = (wal_t *) arg;

    plog("[wal] Log writer is now running!\n");

    while (1) {
        pthread_mutex_lock(&self->mutex);
        while (self->count == 0 && !self->stopping)
            pthread_cond_wait(&self->cond_not_empty, &self->mutex);

        if (self->count == 0 && self->stopping) {
            pthread_mutex_unlock(&self->mutex);
            break;
        }

        unsigned int n = self->count;
        if (n > self->capacity)
            n = self->capacity;
        log_record_t *batch = malloc(n * sizeof(log_record_t));
        if (batch == NULL)
            exit(1);

        for (unsigned int i = 0; i < n; i++) {
            batch[i] = self->buffer[(self->head + i) % self->capacity];
        }
        self->head = (self->head + n) % self->capacity;
        self->count -= n;

        pthread_cond_broadcast(&self->cond_not_full);
        pthread_mutex_unlock(&self->mutex);

        disk_write_batch(self->disk, batch, n);
        free(batch);

        pthread_mutex_lock(&self->mutex);
        pthread_cond_broadcast(&self->cond_durable);
        pthread_mutex_unlock(&self->mutex);
    }

    plog("[wal] Log writer has finished!\n");
    return NULL;
}
