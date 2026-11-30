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

#include <stdbool.h>

void wal_init(wal_t *self, disk_t *disk)
{
    self->disk = disk;
    self->buffer = malloc(config.buffer_size * sizeof(log_record_t));
    self->count = 0;
    self->countinit = 0;
    pthread_mutex_init(&self->mutex, NULL);
    pthread_cond_init(&self->condcliente, NULL);
    pthread_cond_init(&self->condthread, NULL);
    self->acabou = false;

    plog("[wal] Initialized\n");
}

void wal_finalize(wal_t *self)
{
    pthread_mutex_destroy(&self->mutex);
    pthread_cond_destroy(&self->condcliente);
    pthread_cond_destroy(&self->condthread);
    free(self->buffer);

    plog("[wal] Finalized\n");
}

long wal_append(wal_t *self, const char *from, const char *to, int amount)
{
    pthread_mutex_lock(&self->mutex);
    while (self->count - self->countinit >= config.buffer_size) {
        pthread_cond_wait(&self->condcliente, &self->mutex);
    }
    self->buffer[self->count % config.buffer_size].lsn = self->count;
    self->buffer[self->count % config.buffer_size].amount = amount;
    strcpy(self->buffer[self->count % config.buffer_size].from, from);
    strcpy(self->buffer[self->count % config.buffer_size].to, to);
    long contador = self->count;
    self->count++;

    pthread_cond_signal(&self->condthread);
    pthread_mutex_unlock(&self->mutex);


    return contador;
}

void wal_wait_durable(wal_t *self, long lsn)
{
    pthread_mutex_lock(&self->mutex);
    while (lsn >= self->countinit) {
        pthread_cond_wait(&self->condcliente, &self->mutex);
    }
    pthread_mutex_unlock(&self->mutex);
}

void * wal_writer_run(void *arg)
{
    wal_t *self = (wal_t *) arg;

    plog("[wal] Log writer is now running!\n");


    while (true){
        pthread_mutex_lock(&self->mutex);
        while (self->count - self->countinit == 0 && self->acabou == false) {
            pthread_cond_wait(&self->condthread, &self->mutex);
        }
        long contadorinit = self->countinit;
        int quantidade = self->count - contadorinit;
        pthread_mutex_unlock(&self->mutex);

        if (quantidade == 0)
            break;

        log_record_t *vetor2 = malloc(quantidade * sizeof(log_record_t));
        for (int i = 0; i < quantidade; i++) {
            vetor2[i] = self->buffer[(contadorinit + i) % config.buffer_size];
        }

        disk_write_batch(self->disk, vetor2, quantidade);
        free(vetor2);

        pthread_mutex_lock(&self->mutex);
        self->countinit += quantidade;
        pthread_cond_broadcast(&self->condcliente);
        pthread_mutex_unlock(&self->mutex);

        
    }

    plog("[wal] Log writer has finished!\n");
    return NULL;
}

void wal_stop(wal_t *self) {
    pthread_mutex_lock(&self->mutex);
    self->acabou = true;
    pthread_cond_signal(&self->condthread);
    pthread_mutex_unlock(&self->mutex);
}