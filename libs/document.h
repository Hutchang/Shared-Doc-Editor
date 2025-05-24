#ifndef DOCUMENT_H

#define DOCUMENT_H

#include <stdbool.h>  // for bool
#include <stdint.h>   // for uint64_t
#include <pthread.h>  // for pthread_mutex_t
/**
 * This file is the header file for all the document functions. You will be tested on the functions inside markdown.h
 * You are allowed to and encouraged multiple helper functions and data structures, and make your code as modular as possible. 
 * Ensure you DO NOT change the name of document struct.
 */

typedef struct chunk{
    bool            is_list;
    bool            to_delete;
    int             num;
    char            *data;      // pointer to a NUL-terminated buffer of size ≥ length
    size_t          length;    // number of valid bytes in data
    struct chunk    *prev;      // previous chunk in document
    struct chunk    *next;      // next chunk in document
} chunk;

// One log entry for a single client command
typedef struct edit_log_entry {
    char    *user;          // malloc’d copy of the username
    char    *command;       // malloc’d copy of the exact command string
    bool     success;       // true if SUCCESS, false if Reject
    char    *reason;        // if !success, malloc’d rejection reason
} edit_log_entry;

// A bucket of all edits for one version
typedef struct version_log {
    uint64_t                 version;    // e.g. 1, 2, 3, …
    edit_log_entry           *entries;    // dynamic array, length == count
    size_t                   count;
    struct version_log              *next;
} version_log;

typedef struct deleted_pos {
    size_t pos;
    size_t len;
    struct deleted_pos *next;

} deleted_pos;

// typedef struct inserted_pos {
//     size_t pos;
//     size_t len;
//     struct inserted_pos *next;

// } inserted_pos;

typedef struct document{
    chunk                 *head;          // start of the doubly-linked list of chunks
    chunk                 *tail;          // end of the doubly-linked list
    size_t                total_len;     // total number of characters in the document
    /* your existing chunk list… */
    uint64_t              current_version;
    version_log           *logs_head, *logs_tail;
    // scratch space for this version’s pending entries
    edit_log_entry        *pending;
    size_t                pending_count, pending_cap;
    pthread_mutex_t       log_mutex;     // protect pending + logs list
    struct document       *previous_doc;
    deleted_pos           *head_deleted;
    // inserted_pos           *head_inserted;
} document;

// Functions from here onwards.
#endif
