#include "shared.h"

void shared_init(shared_data_t *shared) {
    shared->temperature   = 25.0;
    shared->wet             = 50.0;
    shared->open             = 0;
    shared->speed            = 0;

    shared->write_pending = 0;
    shared->write_open      = 0;
    shared->write_speed     = 0;

    shared->report_dirty  = 0;

    pthread_mutex_init(&shared->lock, NULL);
    pthread_cond_init(&shared->cond, NULL);
}

void shared_destroy(shared_data_t *shared) {
    pthread_mutex_destroy(&shared->lock);
    pthread_cond_destroy(&shared->cond);
}