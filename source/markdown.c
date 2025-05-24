#include "../libs/markdown.h"
#include <assert.h>

// #define SUCCESS 0


chunk *chunk_init(void){
    chunk *c = malloc(sizeof(chunk));
    c->to_delete  = false;
    c->is_list = false;
    c->num = -1;
    c->data = NULL;
    c->length = 0;
    c->prev = NULL;
    c->next = NULL;

    return c;
}

deleted_pos *del_init(size_t pos, size_t len){
    deleted_pos *del = malloc(sizeof(deleted_pos));
    del->pos = pos;
    del->len = len;
    del->next = NULL;
    return del;
}

chunk *find_chunk(document *doc, size_t position, size_t *offset_within_chunk){
    *offset_within_chunk = 0;

    if (!doc || position > doc->total_len){
        *offset_within_chunk = position - doc->total_len; //overflow amount
        return NULL;
    }

    if(position == doc->total_len){
        *offset_within_chunk = doc->tail->length;
        return doc->tail;
    }

    chunk *curr = doc->head;
    size_t index = 0;

    while (curr) {
        if (position <= index + curr->length) {
            // Found the chunk
            *offset_within_chunk = position - index;
            return curr;
        }
        index += curr->length;
        curr = curr->next;
    }

    // Should not happen if total_len is correct
    return NULL;
}

bool has_newline(char *data, size_t length, bool rev){
    if(!rev){
        for(int i = 0; i < length; i++){
            if(data[i] == '\n') return true;
        }
    }
    else{
        for(int i = length -1; i >= 0; i--){
            if(data[i] == '\n') return true;
        } 
    }

    return false;
}

chunk *check_prev(bool *newline, bool *ordered, bool *unordered, chunk *node){
    *newline   = false;
    *ordered   = false;
    *unordered = false;

    chunk *cur = node ? node->prev : NULL;

    while(cur){
        bool newline_found = has_newline(cur->data, cur->length, true);
        if(cur->is_list){
            if(cur->num > 0)  *ordered = true;
            else *unordered = true;
            return cur;
        }
        else if(newline_found){
            *newline = true;
            return cur;
        }
        else{
            cur = cur->prev;
        }
    }

    return NULL;
}

chunk *check_next(bool *newline, bool *ordered, bool *unordered, chunk *node){
    *newline   = false;
    *ordered   = false;
    *unordered = false;

    chunk *cur = node ? node->next : NULL;

    while(cur){
        bool newline_found = has_newline(cur->data, cur->length, false);
        if(cur->is_list){
            if(cur->num > 0)  *ordered = true;
            else *unordered = true;
            return cur;
        }
        else if(newline_found){
            if(cur->next){
                if(cur->next->is_list && cur->next->num > 0 && ((cur->next)->data)[0] != '\n'){
                    *ordered = true;
                    return cur->next;
                }
            }
            *newline = true;
            return cur;
        }
        else{
            cur = cur->next;
        }
    }

    return NULL;
}

void handle_single_cursor(document *doc, size_t pos, size_t *new_pos){
    // if find deleted pos that pos is within shift new_pos to be before
    // if find a deleted portion that impacts pos shift new pos to the left by deleted len
    deleted_pos *curr = doc->head_deleted;
    *new_pos = pos;
    while (curr) {
        if(curr->pos <= pos && pos <= (curr->pos + curr->len)){
            *new_pos = curr->pos;
        }
        curr = curr->next;
    }

}

bool inside_deleted_pos(document *doc, size_t pos){
    deleted_pos *curr = doc->head_deleted;
    
    while (curr) {
        if(curr->pos <= pos && pos <= (curr->pos + curr->len)){
            return true;
        }
        curr = curr->next;
    }

    return false;
}

//this is for new line added/new ordered_list added
void reorder_following(chunk *c, size_t count_start){
    bool newline;
    bool ordered;
    bool unordered;

    chunk *following_chunk = check_next(&newline, &ordered, &unordered, c);
    if (!following_chunk || newline || unordered) return;
    if(ordered){
        following_chunk->num = count_start + 1;
    }

    if(following_chunk->next){
        reorder_following(following_chunk, count_start + 1);
    }
}

const char *markdown_status_string(markdown_status status) {
    switch (status) {
        case SUCCESS: return "SUCCESS";
        case OUTDATED_VERSION: return "OUTDATED_VERSION";
        case INVALID_POSITION: return "INVALID_POSITION";
        case EMPTY_CONTENT: return "EMPTY_CONTENT";
        case MEMORY_ERROR: return "MEMORY_ERROR";
        case UNKNOWN_ERROR: return "UNKNOWN_ERROR";
        default: return "UNKNOWN_STATUS";
    }
}

// === Init and Free and Clone ===
document *markdown_init(void) {
    document *doc = malloc(sizeof(document));
    if (!doc) return NULL;

    doc->head = NULL;
    doc->tail = NULL;
    doc->total_len = 0;
    doc->current_version = 0;

    doc->pending = NULL;
    doc->pending_count = 0;
    doc->pending_cap = 0;

    doc->logs_head = NULL;
    doc->logs_tail = NULL;

    if (pthread_mutex_init(&doc->log_mutex, NULL) != 0) {
        free(doc);
        return NULL;
    }

    doc->previous_doc = document_clone(doc);
    doc->head_deleted = NULL;
    return doc;
}

void markdown_free(document *doc) {
    if (!doc) return;

    // 1) Free all text chunks
    chunk *c = doc->head;
    while (c) {
        chunk *next = c->next;
        free(c->data);
        free(c);
        c = next;
    }

    // 2) Free any pending log entries
    pthread_mutex_lock(&doc->log_mutex);
    for (size_t i = 0; i < doc->pending_count; i++) {
        edit_log_entry *e = &doc->pending[i];
        free(e->user);
        free(e->command);
        if (e->reason) free(e->reason);
    }
    free(doc->pending);

    // 3) Free the versioned logs
    version_log *vl = doc->logs_head;
    while (vl) {
        version_log *next_vl = vl->next;
        for (size_t i = 0; i < vl->count; i++) {
            edit_log_entry *e = &vl->entries[i];
            free(e->user);
            free(e->command);
            if (e->reason) free(e->reason);
        }
        free(vl->entries);
        free(vl);
        vl = next_vl;
    }

    deleted_pos *deleted = doc->head_deleted;
    while(deleted){
        deleted_pos *deleted_next = deleted->next;
        free(deleted);
        deleted = deleted_next;
    }
    
    pthread_mutex_unlock(&doc->log_mutex);

    // 4) Destroy the mutex and free the document struct
    pthread_mutex_destroy(&doc->log_mutex);
    free(doc);
}

document *document_clone(document *src) {
    if (!src) return NULL;

    // 1) Allocate the new document struct
    document *dst = malloc(sizeof *dst);
    if (!dst) return NULL;

    // 2) Copy scalar fields
    dst->total_len      = src->total_len;
    dst->current_version= src->current_version;
    dst->pending_count  = src->pending_count;
    dst->pending_cap    = src->pending_cap;
    dst->logs_head      = NULL;
    dst->logs_tail      = NULL;
    dst->previous_doc   = NULL;
    dst->head_deleted   = NULL;
    dst->pending        = NULL;

    // 3) Deep‐copy the chunk list
    dst->head = dst->tail = NULL;
    for (chunk *c = src->head; c; c = c->next) {
        chunk *n = chunk_init();
        if (!n) goto fail;
        n->length  = c->length;
        n->data    = malloc(n->length + 1);
        if (!n->data) { free(n); goto fail; }
        memcpy(n->data, c->data, n->length+1);
        n->is_list = c->is_list;
        n->num     = c->num;
        n->prev = dst->tail;
        n->next = NULL;
        if (dst->tail) dst->tail->next = n;
        else           dst->head = n;
        dst->tail = n;
    }

    // 4) Deep‐copy the pending‐edits array
    // if (src->pending_cap > 0) {
    //     dst->pending = malloc(src->pending_cap * sizeof *dst->pending);
    //     if (!dst->pending) goto fail;
    //     dst->pending_cap = src->pending_cap;
    //     dst->pending_count = src->pending_count;
    //     for (size_t i = 0; i < src->pending_count; i++) {
    //         edit_log_entry *s = &src->pending[i];
    //         edit_log_entry *d = &dst->pending[i];
    //         d->user    = dup_or_null(s->user);
    //         d->command = dup_or_null(s->command);
    //         d->reason  = dup_or_null(s->reason);
    //         d->success = s->success;
    //     }
    // } else {
    //     dst->pending = NULL;
    // }

    // 5) Deep‐copy the version_logs list
    // for (version_log *v = src->logs_head; v; v = v->next) {
    //     version_log *nv = malloc(sizeof *nv);
    //     if (!nv) goto fail;
    //     nv->version = v->version;
    //     nv->count   = v->count;
    //     nv->entries = malloc(v->count * sizeof *nv->entries);
    //     if (v->count && !nv->entries) { free(nv); goto fail; }
    //     for (size_t i = 0; i < v->count; i++) {
    //         edit_log_entry *se = &v->entries[i];
    //         edit_log_entry *de = &nv->entries[i];
    //         de->user    = dup_or_null(se->user);
    //         de->command = dup_or_null(se->command);
    //         de->reason  = dup_or_null(se->reason);
    //         de->success = se->success;
    //     }
    //     nv->next = NULL;
    //     if (dst->logs_tail) dst->logs_tail->next = nv;
    //     else                dst->logs_head = nv;
    //     dst->logs_tail = nv;
    // }

    // 6) Initialize the new mutex
    if (pthread_mutex_init(&dst->log_mutex, NULL) != 0) {
        goto fail;
    }

    return dst;

fail:
    // On any error, tear down what we've built
    // (you'd implement document_free(dst) here)
    // For brevity, just abort
    perror("clone failed");
    exit(EXIT_FAILURE);
}
// === Edit Commands ===
int markdown_insert(document *doc, uint64_t version, size_t pos, const char *content) {

    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    if (version != doc->current_version) return OUTDATED_VERSION;
    if (!content || content[0] == '\0') return EMPTY_CONTENT; 
    if (pos > doc->total_len) return INVALID_POSITION;

    size_t len = strlen(content);

    chunk *c = chunk_init();

    c->data = malloc(len + 1); 
    if (!c->data) {
        free(c);
        return MEMORY_ERROR;
    }

    memcpy(c->data, content, len);
    c->data[len] = '\0';

    c->length = len;
    c->is_list = false;

    // Case: empty document
    if (doc->head == NULL) {
        doc->head = c;
        doc->tail = c;
        doc->total_len = len;

        return SUCCESS;
    }

    // case non empty
    else{
        size_t offset;
        chunk *to_split = find_chunk(doc, pos, &offset);

        // only the case if adding to the start of the document
        if(offset == 0){
            c->next = to_split;
            to_split->prev = c;
            if(doc->head == to_split){
                doc->head = c;
            }
        }
        // adding at end of chunk
        else if(offset == to_split->length){
            c->prev = to_split;
            c->next = to_split->next;
            if(c->next){
                c->next->prev = c;
            }
            to_split->next = c;
            if(doc->tail == to_split){
                doc->tail = c;
            }
        }

        else{
            //initialise LHS chunk
            chunk *lhs = chunk_init();
            lhs->data = malloc(offset + 1);
            memcpy(lhs->data, to_split->data, offset);
            (lhs->data)[offset] = '\0';
            lhs->length = offset;

            // initialise RHS chunk
            chunk *rhs = chunk_init();
            rhs->data = malloc(to_split->length - offset + 1);
            //may need to come back to check this the "to_split->data + offset" part
            memcpy(rhs->data, to_split->data + offset, to_split->length - offset);
            rhs->length = to_split->length - offset;
            (rhs->data)[rhs->length] = '\0';

            if(doc->head == to_split){
                doc->head = lhs;
            }
            else {
                to_split->prev->next = lhs;
            }

            if(doc->tail == to_split){
                doc->tail = rhs;
            }
            else { 
                to_split->next->prev = rhs;
            }

            // next connections
            lhs->next = c;
            c->next = rhs;
            rhs->next = to_split->next;

            //prev connections
            rhs->prev = c;
            c->prev = lhs;
            lhs->prev = to_split->prev;

            free(to_split->data);
            free(to_split);
            
        }

        doc->total_len += len;
        return SUCCESS;


    }
    return UNKNOWN_ERROR;
}

int markdown_delete(document *doc, uint64_t version, size_t pos, size_t len) {

    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    deleted_pos *del_section = del_init(pos, len);

    if(doc->head_deleted == NULL){
        doc->head_deleted = del_section;
    }
    else {
        deleted_pos *curr = doc->head_deleted;
        while(curr->next){
            curr = curr->next;
        }
        curr->next = del_section;
    }


    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (len == 0)
        return SUCCESS;
    if (pos > doc->total_len)
        return INVALID_POSITION;

    

    // 2) locate start and end
    size_t start_offset, end_offset;
    chunk *start_chunk = find_chunk(doc, pos, &start_offset);
    chunk *end_chunk   = find_chunk(doc, pos + len, &end_offset);
    if (!start_chunk)
        return INVALID_POSITION;

    bool truncated = false;
    size_t overflow = 0;
    if(!end_chunk){
        end_chunk = doc->tail;
        overflow = end_offset;
        end_offset = end_chunk->length;
        truncated = true;
    }

    // 3) deletion entirely within one chunk?
    if (start_chunk == end_chunk) {
        size_t old_len   = start_chunk->length;
        size_t start_off = start_offset;
        size_t end_off   = end_offset;   // = start_offset + len

        // 1) Allocate up to three new chunks
        chunk *lhs = NULL, *del = NULL, *rhs = NULL;

        // 1a) Left side before the deletion
        if (start_off > 0) {
            lhs = chunk_init();
            lhs->length  = start_off;
            lhs->data    = malloc(lhs->length + 1);
            memcpy(lhs->data, start_chunk->data, lhs->length);
            lhs->data[lhs->length] = '\0';
        }

        // 1b) The “to be deleted” middle chunk
        del           = chunk_init();
        del->length   = end_off - start_off;  // == len
        del->data     = malloc(del->length + 1);
        memcpy(del->data,
            start_chunk->data + start_off,
            del->length);
        del->data[del->length] = '\0';
        del->to_delete = true;   // new flag you’ll check later

        // 1c) Right side after the deletion
        if (end_off < old_len) {
            rhs = chunk_init();
            rhs->length  = old_len - end_off;
            rhs->data    = malloc(rhs->length + 1);
            memcpy(rhs->data,
                start_chunk->data + end_off,
                rhs->length);
            rhs->data[rhs->length] = '\0';
        }

        // 2) Splice the three into the list in place of start_chunk
        chunk *before = start_chunk->prev;
        chunk *after  = start_chunk->next;

        // Link before → lhs or before → del
        if (lhs) {
            lhs->prev = before;
            lhs->next = del;
            if (before) before->next = lhs;
            else        doc->head    = lhs;
        } else {
            del->prev = before;
            if (before) before->next = del;
            else        doc->head    = del;
        }

        // Link del → rhs or del → after
        del->next = rhs ? rhs : after;
        if (rhs) {
            rhs->prev = del;
        } else if (after) {
            after->prev = del;
        } else {
            doc->tail = del;
        }

        // If we have a rhs, finish linking it → after
        if (rhs) {
            rhs->next = after;
            if (after) after->prev = rhs;
            else       doc->tail    = rhs;
        }

        // 3) Free the old chunk
        free(start_chunk->data);
        free(start_chunk);
        return SUCCESS;
    }

    // 4) deletion spans multiple chunks
    // 4a) build left fragment (if any)
    size_t old1 = start_chunk->length;
    size_t old2 = end_chunk->length;
    size_t off1 = start_offset;
    size_t off2 = end_offset;  // offset into end_chunk

    // 1) Make lhs + del_start
    chunk *lhs = NULL, *del_start;
    if (off1 > 0) {
        lhs = chunk_init();
        lhs->length  = off1;
        lhs->data    = malloc(off1+1);
        memcpy(lhs->data, start_chunk->data, off1);
        lhs->data[off1] = '\0';
    }
    del_start = chunk_init();
    del_start->length = old1 - off1;
    del_start->data   = malloc(del_start->length+1);
    memcpy(del_start->data,
           start_chunk->data + off1,
           del_start->length);
    del_start->data[del_start->length] = '\0';
    del_start->to_delete = true;

    // 2) Make del_end + rhs
    chunk *del_end, *rhs = NULL;
    if (off2 > 0) {
        del_end = chunk_init();
        del_end->length = off2;
        del_end->data   = malloc(off2+1);
        memcpy(del_end->data,
               end_chunk->data,
               off2);
        del_end->data[off2] = '\0';
        del_end->to_delete = true;
    } else {
        // deletion reaches start of end_chunk
        del_end = NULL;
    }
    if (off2 < old2) {
        rhs = chunk_init();
        rhs->length  = old2 - off2;
        rhs->data    = malloc(rhs->length+1);
        memcpy(rhs->data,
               end_chunk->data + off2,
               rhs->length);
        rhs->data[rhs->length] = '\0';
    }

    // 3) Remember the neighbors
    chunk *before = start_chunk->prev;
    chunk *after  = end_chunk->next;

    // 4) Free the old endpoints
    free(start_chunk->data);
    free(start_chunk);
    free(end_chunk->data);
    free(end_chunk);

    // 5) Splice everything:
    //    before → lhs? → del_start → [middle chunks] → del_end? → rhs? → after

    chunk *first_del = del_start;
    if (lhs) {
        lhs->prev = before;
        lhs->next = del_start;
        if (before) before->next = lhs;
        else        doc->head = lhs;
    } else {
        del_start->prev = before;
        if (before) before->next = del_start;
        else        doc->head = del_start;
    }

    bool ordered_found = false;
    size_t ordered_num_found = 0;

    // link del_start → next chunk
    chunk *cur = del_start;
    // mark all original interior chunks deleted
    while (cur->next && cur->next != after && cur->next != del_end) {
        if(cur->is_list && cur->num > 0){
            if(!ordered_found){
                ordered_found = true;
                ordered_num_found = cur->num;
            }
        }
        cur->to_delete = true;
        cur = cur->next;

    }

    // link into del_end (if any) or rhs
    if (del_end) {
        cur->next     = del_end;
        del_end->prev = cur;
        cur           = del_end;
    }

    if (rhs) {
        cur->next = rhs;
        rhs->prev = cur;
        cur       = rhs;
    }

    // finally attach to after
    cur->next = after;
    if (after) after->prev = cur;
    else       doc->tail   = cur;
    

    if(ordered_found){
        chunk *anchor = lhs ? lhs : before;
        reorder_following(anchor, ordered_num_found-1);
    }
    // will need to consider the case that u delete the space between two lists forming 1!!!!

    return SUCCESS;
}

// === Formatting Commands ===
int markdown_newline(document *doc, uint64_t version, size_t pos) {

    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;
    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;


    size_t offset;
    chunk *to_split = find_chunk(doc, pos, &offset);
    if (!to_split) return INVALID_POSITION;

    chunk *lhs;
    chunk *rhs;

    // pos == 0; can only happen at start of document
    if(offset == 0){
        char *new_data = malloc(to_split->length + 2); //+1 for null byte + 1 for newline
        new_data[0] = '\n';
        memcpy(new_data + 1, to_split->data, to_split->length + 1);
        to_split->length += 1;
        free(to_split->data);
        to_split->data = new_data;
    }

    else if(offset == to_split->length){
        to_split->data = realloc(to_split->data, to_split->length + 2);
        to_split->length += 1;
        (to_split->data)[to_split->length - 1] = '\n';
        (to_split->data)[to_split->length] = '\0';

    }

    else{
        lhs = chunk_init();
        lhs->data = malloc(offset + 2); // +1 for null byte + 1 for newline
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\n';
        (lhs->data)[offset + 1] = '\0';
        lhs->length = offset + 1;

        //crete rhs node
        rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
        // delete old data
        free(to_split->data);
        // connect lhs and rhs into linked list

        lhs->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split);
        to_split = NULL;
    }

    bool newline;
    bool ordered;
    bool unordered;

    chunk *next_formatted;
    //shouldnt happed
    if(offset == 0){
        next_formatted = check_next(&newline, &ordered, &unordered, to_split);
    }  
    else if (to_split && offset == to_split->length - 1){
        next_formatted = check_next(&newline, &ordered, &unordered, to_split);
    }
    else {
        next_formatted = check_next(&newline, &ordered, &unordered, lhs);
    }

    if(next_formatted && ordered){
        if(next_formatted->num > 1){
            next_formatted->num = 1;
            reorder_following(next_formatted, 1); //only if the next instance of a list doesnt start at 1
            // meaning the newline dirupted the current list
        }
    }



    doc->total_len += 1;
    return SUCCESS;
}

int markdown_heading(document *doc, uint64_t version, size_t level, size_t pos) {
    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;
    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;


    size_t offset;
    bool newline_needed = true;
    chunk *to_split = find_chunk(doc, pos, &offset);

    bool newline;
    bool ordered;
    bool unordered;

    chunk *next_formatted;
    

    // pos == 0; can only happen at start of document
    if(offset == 0){
        char *new_data = malloc(to_split->length + 1 + level + 1); //  +1 for null byte +1 for space +level for level of header
        //new_data[0] = '\n';
        for(int i = 0; i < level; i++){
            new_data[i] = '#'; // add header level
        }
        new_data[level] = ' '; //add space
        memcpy(new_data + level + 1, to_split->data, to_split->length);
        to_split->length += level + 1;
        free(to_split->data);
        to_split->data = new_data;
        to_split->data[to_split->length] = '\0';
        newline_needed = false;
    }

    else if(offset == to_split->length){
        if((to_split->data)[to_split->length - 1] == '\n'){
            newline_needed = false;
        }
        chunk *c = chunk_init();
        if(newline_needed){
            c->data = malloc((1+level+1) + 1); //newline + header level + space + null byte
            c->length = level + 2;
            c->data[0] = '\n';
            for(int i = 0; i < level; i++){
                (c->data)[i + 1] = '#'; // add header level pushed back for newline
            }
        }
        else{
            c->data = malloc((level+1) + 1); //header level + space + null byte
            c->length = level + 1;
            for(int i = 0; i < level; i++){
                (c->data)[i] = '#'; // add header level
            }
        }

        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        
        c->next = to_split->next;
        to_split->next = c;
        c->prev = to_split;
        // may need some carry on logic if to_split is part of a list

        if(doc->tail == to_split) doc->tail = c;
        
        else if(c->next){
            c->next->prev = c;
        }

    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;
        if(to_split->is_list) lhs->is_list = true;
        else                  lhs->is_list = false;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
        rhs->is_list = false;


        if((to_split->data)[offset - 1] == '\n'){
            newline_needed = false;
        }
        chunk *c = chunk_init();
        if(newline_needed){
            c->data = malloc((1+level+1) + 1); //newline + header level + space + null byte
            c->length = level + 2;
            c->data[0] = '\n';
            for(int i = 0; i < level; i++){
                (c->data)[i + 1] = '#'; // add header level pushed back for newline
            }
        }
        else{
            c->data = malloc((level+1) + 1); //header level + space + null byte
            c->length = level + 1;
            for(int i = 0; i < level; i++){
                (c->data)[i] = '#'; // add header level
            }
        }

        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        c->is_list = false;


        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c;
        c->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c;
        c->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);
        to_split = NULL;

        next_formatted = check_next(&newline, &ordered, &unordered, c);


    }

    
    //shouldnt happed
    if(offset == 0){
        next_formatted = check_next(&newline, &ordered, &unordered, to_split);
    }  
    else if (to_split != NULL && offset == to_split->length){
        next_formatted = check_next(&newline, &ordered, &unordered, to_split->next); //to_split->next = c
    }

    if(next_formatted && ordered){
        if(next_formatted->num > 1){
            next_formatted->num = 1;
            reorder_following(next_formatted, 1); //only if the next instance of a list doesnt start at 0
            // meaning the newline dirupted the current list
        }
    }

    if(!newline_needed) doc->total_len += level + 1; //level + space
    else doc->total_len += level + 2; // newline + level + space
    return SUCCESS;
}

int markdown_bold(document *doc, uint64_t version, size_t start, size_t end) {
    // size_t new_pos;
    // size_t new_end;
    // handle_single_cursor(doc, start, &new_pos);
    // handle_single_cursor(doc, end, &new_end);
    // start = new_pos;
    // end = new_end;
    
    
    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (start > doc->total_len || end > doc->total_len)
        return INVALID_POSITION;

    chunk *c1 = chunk_init();
    chunk *c2 = chunk_init();

    char *d1 = malloc(3);
    d1[0] = '*';
    d1[1] = '*';
    d1[2] = '\0';
    c1->data = d1;
    c1->length = 2;

    char *d2 = malloc(3);
    d2[0] = '*';
    d2[1] = '*';
    d2[2] = '\0';
    c2->data = d2;
    c2->length = 2;

    size_t offset;
    chunk *to_split = find_chunk(doc, start, &offset);

    // should only happen at the start of the docuemnt
    if(offset == 0){
        c1->next = to_split;
        to_split->prev = c1;
        doc->head = c1; 
    }

    else if(offset == to_split->length){
        c1->prev = to_split;
        c1->next = to_split->next;
        if(c1->next) c1->next->prev = c1;
        else doc->tail = c1;
        to_split->next = c1; 
    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c1;
        c1->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c1;
        c1->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);
    }
    doc->total_len += 2;


    to_split = find_chunk(doc, end + 2, &offset); // + 2 becuase i just inserted the other 2

    // shouldn't happen
    if(offset == 0){
        c2->next = to_split;
        to_split->prev = c2;
        doc->head = c2; 
        printf("error occured\n");
    }

    else if(offset == to_split->length){
        c2->prev = to_split;
        c2->next = to_split->next;
        if(c2->next) c2->next->prev = c2;
        else doc->tail = c2;
        to_split->next = c2; 
    }

    else{
        chunk *lhs2 = chunk_init();
        lhs2->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs2->data, to_split->data, offset);
        (lhs2->data)[offset] = '\0';
        lhs2->length = offset;

        //crete rhs node
        chunk *rhs2 = chunk_init();
        // copy data
        rhs2->data = malloc(to_split->length - offset + 1);
        rhs2->length = to_split->length - offset;
        memcpy(rhs2->data, to_split->data + offset, rhs2->length + 1);
        (rhs2->data)[rhs2->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs2->next = c2;
        c2->next = rhs2;
        rhs2->next = to_split->next;

        rhs2->prev = c2;
        c2->prev = lhs2;
        lhs2->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs2;
        else to_split->prev->next = lhs2;

        if(doc->tail == to_split) doc->tail = rhs2;
        else to_split->next->prev = rhs2;

        // free to_split
        free(to_split->data);
        free(to_split);
    }


    doc->total_len += 2;

    return SUCCESS;
}

int markdown_italic(document *doc, uint64_t version, size_t start, size_t end) {

    // size_t new_pos;
    // size_t new_end;
    // handle_single_cursor(doc, start, &new_pos);
    // handle_single_cursor(doc, end, &new_end);
    // start = new_pos;
    // end = new_end;
    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (start > doc->total_len || end > doc->total_len)
        return INVALID_POSITION;

    chunk *c1 = chunk_init();
    chunk *c2 = chunk_init();

    char *d1 = malloc(2);
    d1[0] = '*';
    d1[1] = '\0';
    c1->data = d1;
    c1->length = 1;

    char *d2 = malloc(2);
    d2[0] = '*';
    d2[1] = '\0';
    c2->data = d2;
    c2->length = 1;

    size_t offset;
    chunk *to_split = find_chunk(doc, start, &offset);

    // should only happen at the start of the docuemnt
    if(offset == 0){
        c1->next = to_split;
        to_split->prev = c1;
        doc->head = c1; 
    }

    else if(offset == to_split->length){
        c1->prev = to_split;
        c1->next = to_split->next;
        if(c1->next) c1->next->prev = c1;
        else doc->tail = c1;
        to_split->next = c1; 
    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c1;
        c1->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c1;
        c1->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);
    }
    doc->total_len += 1;

    to_split = find_chunk(doc, end + 1, &offset); // plus 1 for the same reason as bold insert

    // shouldn't happen
    if(offset == 0){
        c2->next = to_split;
        to_split->prev = c2;
        doc->head = c2; 
        printf("error occured\n");
    }

    else if(offset == to_split->length){
        c2->prev = to_split;
        c2->next = to_split->next;
        if(c2->next) c2->next->prev = c2;
        else doc->tail = c2;
        to_split->next = c2; 
    }

    else{
        chunk *lhs2 = chunk_init();
        lhs2->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs2->data, to_split->data, offset);
        (lhs2->data)[offset] = '\0';
        lhs2->length = offset;

        //crete rhs node
        chunk *rhs2 = chunk_init();
        // copy data
        rhs2->data = malloc(to_split->length - offset + 1);
        rhs2->length = to_split->length - offset;
        memcpy(rhs2->data, to_split->data + offset, rhs2->length + 1);
        (rhs2->data)[rhs2->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs2->next = c2;
        c2->next = rhs2;
        rhs2->next = to_split->next;

        rhs2->prev = c2;
        c2->prev = lhs2;
        lhs2->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs2;
        else to_split->prev->next = lhs2;

        if(doc->tail == to_split) doc->tail = rhs2;
        else to_split->next->prev = rhs2;

        // free to_split
        free(to_split->data);
        free(to_split);
    }

    doc->total_len += 1;

    return SUCCESS;
}

int markdown_blockquote(document *doc, uint64_t version, size_t pos) {
    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;

    size_t offset;
    bool newline_needed = true;
    chunk *to_split = find_chunk(doc, pos, &offset);
    
    chunk *c = chunk_init();
    
    // pos == 0; can only happen at start of document
    if(offset == 0){
        c->data = malloc(4); //+ for null byte + for space + newline + >
        c->data[0] = '\n';
        c->data[1] = '>';
        c->data[2] =' ';
        c->data[3] = '\0';
    
        c->length = 3;
    
        c->next = to_split;
        to_split->prev = c;
        doc->head = c;
    }
    
    else if(offset == to_split->length){
        if((to_split->data)[to_split->length - 1] == '\n'){
                newline_needed = false;
        }
            
        if(newline_needed){
            c->data = malloc(4); //newline + > + space + null byte
            c->length = 3;
            c->data[0] = '\n';
            c->data[1] = '>';
    
        }
        else{
            c->data = malloc(3); //> + space + null byte
            c->length = 2;
            c->data[0] = '>';
        }
    
        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
            
        c->next = to_split->next;
        to_split->next = c;
        c->prev = to_split;
        // may need some carry on logic if to_split is part of a list
    
        if(doc->tail == to_split) doc->tail = c;
            
        else if(c->next){
            c->next->prev = c;
        }
    
    }
    
    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;
    
        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
    
    
        if((to_split->data)[offset - 1] == '\n'){
            newline_needed = false;
        }
    
        if(newline_needed){
            c->data = malloc(4); //newline + > + space + null byte
            c->length = 3;
            c->data[0] = '\n';
            c->data[1] = '>';
        }
        else{
            c->data = malloc(3); //> + space + null byte
            c->length = 2;
            c->data[0] = '>';
        }
    
        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        c->is_list = false;
        c->num = -1;
    
    
        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c;
        c->next = rhs;
        rhs->next = to_split->next;
    
        rhs->prev = c;
        c->prev = lhs;
        lhs->prev = to_split->prev;
    
        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;
    
        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;
    
        // free to_split
        free(to_split->data);
        free(to_split);
    
    }
    
    if(!newline_needed) doc->total_len += 2; //> + space
    else doc->total_len += 3; // newline + > + space

    bool newline;
    bool ordered;
    bool unordered;

    chunk *next_formatted = check_next(&newline, &ordered, &unordered, c);

    if(next_formatted && ordered){
        if(next_formatted->num > 1){
            next_formatted->num = 1;
            reorder_following(next_formatted, 1); //only if the next instance of a list doesnt start at 1
            // meaning the newline dirupted the current list
        }
    }

    return SUCCESS;
}

int markdown_ordered_list(document *doc, uint64_t version, size_t pos) {
    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;

    size_t offset;
    bool newline_needed = true;
    chunk *to_split = find_chunk(doc, pos, &offset);
    
    chunk *c = chunk_init();
    
    // pos == 0; can only happen at start of document
    if(offset == 0){
        c->data = malloc(4); //+1 for null byte +1 for space + num + dot
        c->data[0] = ' ';
        c->data[1] ='.';
        c->data[2] = ' ';
        c->data[3] = '\0';
    
        c->length = 3;
    
        c->next = to_split;
        to_split->prev = c;
        doc->head = c;
    
        c->is_list = true;
        newline_needed = false;
    }
    
    else if(offset == to_split->length){
        if((to_split->data)[to_split->length - 1] == '\n'){
                newline_needed = false;
        }
            
        if(newline_needed){
            c->data = malloc(5); //newline + space + dot + space + null byte
            c->length = 4;
            c->data[0] = '\n';
            c->data[1] = ' ';
            c->data[2] = '.';
    
        }
        else{
            c->data = malloc(4); //dash + space + null byte
            c->length = 3;
            c->data[0] = ' ';
            c->data[1] = '.';
        }
    
        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
            
        c->next = to_split->next;
        to_split->next = c;
        c->prev = to_split;
        c->is_list = true;
        // may need some carry on logic if to_split is part of a list
    
        if(doc->tail == to_split) doc->tail = c;
            
        else if(c->next){
            c->next->prev = c;
        }
    
    }
    
    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;
    
        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
    
    
        if((to_split->data)[offset - 1] == '\n'){
            newline_needed = false;
        }
    
        if(newline_needed){
            c->data = malloc(5); //newline + space + dot + space + null byte
            c->length = 4;
            c->data[0] = '\n';
            c->data[1] = ' ';
            c->data[2] = '.';
        }
        else{
            c->data = malloc(4); //dash + space + null byte
            c->length = 3;
            c->data[0] = ' ';
            c->data[1] = '.';
        }
    
        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        c->is_list = true;
    
    
        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c;
        c->next = rhs;
        rhs->next = to_split->next;
    
        rhs->prev = c;
        c->prev = lhs;
        lhs->prev = to_split->prev;
    
        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;
    
        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;
    
        // free to_split
        free(to_split->data);
        free(to_split);
    
    }
    
    if(!newline_needed) doc->total_len += 3; //num + dot + space
    else doc->total_len += 4; // newline + num + dot + space

    bool newline;
    bool ordered;
    bool unordered;

    chunk *anchor = c;
    if(!newline_needed) anchor = c->prev;

    chunk *previous = check_prev(&newline, &ordered, &unordered, anchor);

    if(newline || previous == NULL || unordered){
        c->num = 1;
    }
    else if(ordered){
        c->num = previous->num + 1;
    }

    chunk *next_formatted = check_next(&newline, &ordered, &unordered, c);

    if(next_formatted && ordered){
        next_formatted->num = c->num + 1;
        reorder_following(next_formatted, next_formatted->num); //only if the next instance of a list doesnt start at 0
        // meaning the newline dirupted the current list
        
    }
    
    return SUCCESS;
}

int markdown_unordered_list(document *doc, uint64_t version, size_t pos) {
    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;


    size_t offset;
    bool newline_needed = true;
    chunk *to_split = find_chunk(doc, pos, &offset);

    chunk *c = chunk_init();

    // pos == 0; can only happen at start of document
    if(offset == 0){
        c->data = malloc(3); //+1 for null byte +1 for space  + dash
        c->data[0] = '-';
        c->data[1] =' ';
        c->data[2] = '\0';

        c->length = 2;

        c->next = to_split;
        to_split->prev = c;
        doc->head = c;

        c->is_list = true;
        newline_needed = false;
    }

    else if(offset == to_split->length){
        if((to_split->data)[to_split->length - 1] == '\n'){
            newline_needed = false;
        }
        
        if(newline_needed){
            c->data = malloc(4); //newline + dash + space + null byte
            c->length = 3;
            c->data[0] = '\n';
            c->data[1] = '-';

        }
        else{
            c->data = malloc(3); //dash + space + null byte
            c->length = 2;
            c->data[0] = '-';
        }

        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        
        c->next = to_split->next;
        to_split->next = c;
        c->prev = to_split;
        c->is_list = true;
        // may need some carry on logic if to_split is part of a list

        if(doc->tail == to_split) doc->tail = c;
        
        else if(c->next){
            c->next->prev = c;
        }

    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';


        if((to_split->data)[offset - 1] == '\n'){
            newline_needed = false;
        }

        if(newline_needed){
            c->data = malloc(4); //newline + dash + space + null byte
            c->length = 3;
            c->data[0] = '\n';
            c->data[1] = '-';
        }
        else{
            c->data = malloc(3); //dash + space + null byte
            c->length = 2;
            c->data[0] = '-';
        }

        (c->data)[c->length - 1] = ' ';
        (c->data)[c->length] = '\0';
        c->is_list = true;


        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c;
        c->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c;
        c->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);

    }

    if(!newline_needed) doc->total_len += 2; //dash + space
    else doc->total_len += 3; // newline + dash + space
    return SUCCESS;
}

int markdown_code(document *doc, uint64_t version, size_t start, size_t end) {

    // size_t new_pos;
    // size_t new_end;
    // handle_single_cursor(doc, start, &new_pos);
    // handle_single_cursor(doc, end, &new_end);
    // start = new_pos;
    // end = new_end;

    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (start > doc->total_len || end > doc->total_len)
        return INVALID_POSITION;

    chunk *c1 = chunk_init();
    chunk *c2 = chunk_init();

    char *d1 = malloc(2);
    d1[0] = '`';
    d1[1] = '\0';
    c1->data = d1;
    c1->length = 1;

    char *d2 = malloc(2);
    d2[0] = '`';
    d2[1] = '\0';
    c2->data = d2;
    c2->length = 1;

    size_t offset;
    chunk *to_split = find_chunk(doc, start, &offset);

    // should only happen at the start of the docuemnt
    if(offset == 0){
        c1->next = to_split;
        to_split->prev = c1;
        doc->head = c1; 
    }

    else if(offset == to_split->length){
        c1->prev = to_split;
        c1->next = to_split->next;
        if(c1->next) c1->next->prev = c1;
        else doc->tail = c1;
        to_split->next = c1; 
    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c1;
        c1->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c1;
        c1->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);
    }

    doc->total_len += 1;
    to_split = find_chunk(doc, end + 1, &offset); // plus 1 to account for new ' character

    // shouldn't happen
    if(offset == 0){
        c2->next = to_split;
        to_split->prev = c2;
        doc->head = c2; 
        printf("error occured\n");
    }

    else if(offset == to_split->length){
        c2->prev = to_split;
        c2->next = to_split->next;
        if(c2->next) c2->next->prev = c2;
        else doc->tail = c2;
        to_split->next = c2; 
    }

    else{
        chunk *lhs2 = chunk_init();
        lhs2->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs2->data, to_split->data, offset);
        (lhs2->data)[offset] = '\0';
        lhs2->length = offset;

        //crete rhs node
        chunk *rhs2 = chunk_init();
        // copy data
        rhs2->data = malloc(to_split->length - offset + 1);
        rhs2->length = to_split->length - offset;
        memcpy(rhs2->data, to_split->data + offset, rhs2->length + 1);
        (rhs2->data)[rhs2->length] = '\0';

        // connect lhs and rhs into linked list and c inbetween
        lhs2->next = c2;
        c2->next = rhs2;
        rhs2->next = to_split->next;

        rhs2->prev = c2;
        c2->prev = lhs2;
        lhs2->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs2;
        else to_split->prev->next = lhs2;

        if(doc->tail == to_split) doc->tail = rhs2;
        else to_split->next->prev = rhs2;

        // free to_split
        free(to_split->data);
        free(to_split);
    }


    doc->total_len += 1;
    return SUCCESS;
}

int markdown_horizontal_rule(document *doc, uint64_t version, size_t pos) {

    size_t new_pos;

    handle_single_cursor(doc, pos, &new_pos);

    pos = new_pos;

    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (pos > doc->total_len)
        return INVALID_POSITION;

    size_t offset;
    bool newline_needed = true;
    bool back_newline_needed = true;
    chunk *to_split = find_chunk(doc, pos, &offset);
    
    chunk *c = chunk_init();
    
    // pos == 0; can only happen at start of document
    if(offset == 0){
        if(to_split->next && (to_split->next->data)[0] == '\n'){
            back_newline_needed = false;
        }
        if(back_newline_needed){
            c->data = malloc(6); //newline + 3 dashes + newline + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\n'; 
            c->data[5] = '\0';
            c->length = 5;
        }
        else{
            c->data = malloc(5); //newline + 3 dashes + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\0';
            c->length = 4;
        }
    
        c->next = to_split;
        to_split->prev = c;
        doc->head = c; // because offset should only equal 0 when start of document
    }
    
    else if(offset == to_split->length){
        if((to_split->data)[to_split->length - 1] == '\n'){
            newline_needed = false;
        }
        if(to_split->next && (to_split->next->data)[0] == '\n'){
            back_newline_needed = false;
        }
            
        if(newline_needed && back_newline_needed){
            c->data = malloc(6); //newline + 3 dashes + newline + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\n'; 
            c->data[5] = '\0';
            c->length = 5;
    
        }
        else if (!newline_needed && back_newline_needed) {
            c->data = malloc(5); // 3 dashes + newline + null byte
            c->data[0] = '-';
            c->data[1] ='-';
            c->data[2] ='-';
            c->data[3] = '\n'; 
            c->data[4] = '\0';
            c->length = 4;
        }

        else if (newline_needed && !back_newline_needed){
            c->data = malloc(5); //newline + 3 dashes + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\0';
            c->length = 4;
        }
        else{
           c->data = malloc(4); //3 dashes + null byte
            c->data[0] = '-';
            c->data[1] ='-';
            c->data[2] ='-';
            c->data[3] = '\0';
            c->length = 3; 
        }
            
        c->next = to_split->next;
        to_split->next = c;
        c->prev = to_split;
    
        if(doc->tail == to_split) doc->tail = c;
            
        else if(c->next){
            c->next->prev = c;
        }
    
    }
    
    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;
        if(to_split->is_list) lhs->is_list = true;
        else                  lhs->is_list = false;
    
        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
        rhs->is_list = false;
    
    
        if((to_split->data)[offset - 1] == '\n'){
            newline_needed = false;
        }
        if((to_split->data)[offset] == '\n'){
            back_newline_needed = false;
        }
    
        if(newline_needed && back_newline_needed){
            c->data = malloc(6); //newline + 3 dashes + newline + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\n'; 
            c->data[5] = '\0';
            c->length = 5;
    
        }
        else if (!newline_needed && back_newline_needed) {
            c->data = malloc(5); // 3 dashes + newline + null byte
            c->data[0] = '-';
            c->data[1] ='-';
            c->data[2] ='-';
            c->data[3] = '\n'; 
            c->data[4] = '\0';
            c->length = 4;
        }

        else if (newline_needed && !back_newline_needed){
            c->data = malloc(5); //newline + 3 dashes + null byte
            c->data[0] = '\n';
            c->data[1] = '-';
            c->data[2] ='-';
            c->data[3] ='-';
            c->data[4] = '\0';
            c->length = 4;
        }
        else{
           c->data = malloc(4); //3 dashes + null byte
            c->data[0] = '-';
            c->data[1] ='-';
            c->data[2] ='-';
            c->data[3] = '\0';
            c->length = 3; 
        }
    
    
        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c;
        c->next = rhs;
        rhs->next = to_split->next;
    
        rhs->prev = c;
        c->prev = lhs;
        lhs->prev = to_split->prev;
    
        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;
    
        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;
    
        // free to_split
        free(to_split->data);
        free(to_split);
    
    }
    
    doc->total_len += c->length;

    
    bool newline;
    bool ordered;
    bool unordered;

    chunk *next_formatted = check_next(&newline, &ordered, &unordered, c);

    if(next_formatted && ordered){
        if(next_formatted->num > 1){
            next_formatted->num = 1;
            reorder_following(next_formatted, 1); //only if the next instance of a list doesnt start at 1
            // meaning the newline dirupted the current list
        }
    }
    return SUCCESS;
}

int markdown_link(document *doc, uint64_t version, size_t start, size_t end, const char *url) {
    size_t new_pos;
    size_t new_end;
    handle_single_cursor(doc, start, &new_pos);
    handle_single_cursor(doc, end, &new_end);
    start = new_pos;
    end = new_end;

    // 1) validate inputs
    if (version != doc->current_version)
        return OUTDATED_VERSION;
    if (start > doc->total_len || end > doc->total_len || start >= end)
        return INVALID_POSITION;

    chunk *c1 = chunk_init();
    chunk *c2 = chunk_init();

    size_t len = strlen(url);

    char *d1 = malloc(2);
    d1[0] = '[';
    d1[1] = '\0';
    c1->data = d1;
    c1->length = 1;

    char *d2 = malloc(len + 3 + 1); // 3 brackets + link + null byte
    d2[0] = ']';
    d2[1] = '(';
    memcpy(d2 + 2, url, len);
    c2->data = d2;
    c2->length = 3 + len;
    c2->data[len + 2] = ')';
    c2->data[len + 3] = '\0';

    size_t offset;
    chunk *to_split = find_chunk(doc, start, &offset);

    // should only happen at the start of the docuemnt
    if(offset == 0){
        c1->next = to_split;
        to_split->prev = c1;
        doc->head = c1; 
    }

    else if(offset == to_split->length){
        c1->prev = to_split;
        c1->next = to_split->next;
        if(c1->next) c1->next->prev = c1;
        else doc->tail = c1;
        to_split->next = c1; 
    }

    else{
        chunk *lhs = chunk_init();
        lhs->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs->data, to_split->data, offset);
        (lhs->data)[offset] = '\0';
        lhs->length = offset;
        if(to_split->is_list) lhs->is_list = true;
        else                  lhs->is_list = false;

        //crete rhs node
        chunk *rhs = chunk_init();
        // copy data
        rhs->data = malloc(to_split->length - offset + 1);
        rhs->length = to_split->length - offset;
        memcpy(rhs->data, to_split->data + offset, rhs->length + 1);
        (rhs->data)[rhs->length] = '\0';
        rhs->is_list = false;

        // connect lhs and rhs into linked list and c inbetween
        lhs->next = c1;
        c1->next = rhs;
        rhs->next = to_split->next;

        rhs->prev = c1;
        c1->prev = lhs;
        lhs->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs;
        else to_split->prev->next = lhs;

        if(doc->tail == to_split) doc->tail = rhs;
        else to_split->next->prev = rhs;

        // free to_split
        free(to_split->data);
        free(to_split);
    }

    doc->total_len += 1;
    to_split = find_chunk(doc, end + 1, &offset);

    // shouldn't happen
    if(offset == 0){
        c2->next = to_split;
        to_split->prev = c2;
        doc->head = c2; 
        printf("error occured\n");
    }

    else if(offset == to_split->length){
        c2->prev = to_split;
        c2->next = to_split->next;
        if(c2->next) c2->next->prev = c2;
        else doc->tail = c2;
        to_split->next = c2; 
    }

    else{
        chunk *lhs2 = chunk_init();
        lhs2->data = malloc(offset + 1); // +1 for null byte
        memcpy(lhs2->data, to_split->data, offset);
        (lhs2->data)[offset] = '\0';
        lhs2->length = offset;
        if(to_split->is_list) lhs2->is_list = true;
        else                  lhs2->is_list = false;

        //crete rhs node
        chunk *rhs2 = chunk_init();
        // copy data
        rhs2->data = malloc(to_split->length - offset + 1);
        rhs2->length = to_split->length - offset;
        memcpy(rhs2->data, to_split->data + offset, rhs2->length + 1);
        (rhs2->data)[rhs2->length] = '\0';
        rhs2->is_list = false;

        // connect lhs and rhs into linked list and c inbetween
        lhs2->next = c2;
        c2->next = rhs2;
        rhs2->next = to_split->next;

        rhs2->prev = c2;
        c2->prev = lhs2;
        lhs2->prev = to_split->prev;

        if(to_split == doc->head) doc->head = lhs2;
        else to_split->prev->next = lhs2;

        if(doc->tail == to_split) doc->tail = rhs2;
        else to_split->next->prev = rhs2;

        // free to_split
        free(to_split->data);
        free(to_split);
    }

    doc->total_len += len + 3; // url length + ]()


    return SUCCESS;
}

// === Utilities ===
void markdown_print(const document *doc, FILE *stream) {
    if (!doc || !stream) return;

    for (chunk *c = doc->head; c; c = c->next) {
        if (c->is_list && c->num > 0) {
            c->data[c->length - 3] = '0' + c->num;
            fputs(c->data, stream);
        }
        else{
            fputs(c->data, stream);
        }
    }
}

char *markdown_flatten(const document *doc) {
    document *prev_doc  = doc->previous_doc;
    size_t length = prev_doc->total_len;
    char *res = malloc(length + 1);

    size_t index = 0;

    for (chunk *c = prev_doc->head; c; c = c->next) {
        if (c->is_list && c->num > 0) {
            c->data[c->length - 3] = '0' + c->num;
        }
        for(int i = 0; i < c->length; i++){
            res[index++] = (c->data)[i];
        }
    }

    res[length] = '\0';
    return res;
}

// === Versioning ===
void markdown_increment_version(document *doc) {

    size_t removed = 0;
    chunk *cur = doc->head;
    while (cur) {
        chunk *next = cur->next;
        if (cur->is_deleted) {
            // Accumulate length so we can adjust total_len
            removed += cur->length;

            // Unlink `cur` from the list
            if (cur->prev)       cur->prev->next = cur->next;
            else /* head */      doc->head       = cur->next;
            if (cur->next)       cur->next->prev = cur->prev;
            else /* tail */      doc->tail       = cur->prev;

            // Free its data and the chunk itself
            free(cur->data);
            free(cur);
        }
        cur = next;
    }

    doc->total_len -= removed;
    
    doc->current_version++;
    if(doc->previous_doc){
        markdown_free(doc->previous_doc);
    }
    document *new_prev = document_clone(doc);
    doc->previous_doc = new_prev;


    // pthread_mutex_lock(&doc->log_mutex);

    // // 1) Move pending edits into a new version_log node
    // version_log *vl = malloc(sizeof *vl);
    // if (!vl) {
    //     pthread_mutex_unlock(&doc->log_mutex);
    //     return;  // or handle OOM
    // }
    // vl->version = doc->current_version + (doc->pending_count > 0);
    // vl->count   = doc->pending_count;
    // vl->entries = malloc(sizeof *vl->entries * vl->count);
    // if (vl->count && !vl->entries) {
    //     free(vl);
    //     pthread_mutex_unlock(&doc->log_mutex);
    //     return;  // or handle OOM
    // }
    // // Copy all the pending entries into this version’s log
    // for (size_t i = 0; i < vl->count; i++) {
    //     vl->entries[i] = doc->pending[i];
    // }
    // vl->next = NULL;

    // // 2) Append to the end of your version‐log linked list
    // if (doc->logs_tail) {
    //     doc->logs_tail->next = vl;
    // } else {
    //     doc->logs_head = vl;
    // }
    // doc->logs_tail = vl;

    // // 3) Increment the version number if there was at least one edit
    // if (doc->pending_count > 0) {
    //     doc->current_version++;
    // }
    // // (Even if no edits were pending, you’ll still broadcast VERSION N as per spec)

    // // 4) Clear out the pending buffer
    // doc->pending_count = 0;

    // pthread_mutex_unlock(&doc->log_mutex);
}


// void test_foobar_helloworld(void) {
//     printf("=== FOOBAR AND HELLOWORLD TEST ===\n\n");

//     // Test 1: FooBar scenario - Delete entire string and insert new content
//     printf("Test 1: Delete content and insert Foo + Bar\n");

//     document *doc = markdown_init();
//     assert(doc != NULL);

//     // Add initial content
//     assert(markdown_insert(doc, 0, 0, "Hello, World.") == 0);
//     printf("Initial content: 'Hello, World.'\n");

//     // Apply changes to solidify initial content
//     //markdown_increment_version(doc);

//     char *content = markdown_flatten(doc);
//     printf("After initial insert: '%s'\n", content);
//     assert(strcmp(content, "Hello, World.") == 0);
//     free(content);

//     assert(markdown_ordered_list(doc, 0, 2) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_ordered_list(doc, 0, 0) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_ordered_list(doc, 0, 5) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_newline(doc, 0, 17) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_ordered_list(doc, 0, 18) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_newline(doc, 0, 15) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     printf("\n\nnext update\n\n");

//     assert(markdown_ordered_list(doc, 0, 16) == 0);
//     content = markdown_flatten(doc);
//     printf("%s\n", content);
//     free(content);

//     // Delete the entire content
//     // assert(markdown_delete(doc, 0, 0, 13) == 0);
//     // assert(doc->total_len == 0);
//     // printf("Deleted 'Hello, World.' (13 chars)\n");
//     // Insert Bar at position 0 (beginning of document)
//     // assert(markdown_insert(doc, 0, 0, "Bar") == 0);
//     // printf("Inserted 'Bar' at position 0\n");

//     // // Insert Foo at position 0 (before Bar)
//     // assert(markdown_insert(doc, 0, 0, "Foo") == 0);
//     // printf("Inserted 'Foo' at position 0\n");

//     // // Verify changes aren't applied yet
//     // content = markdown_flatten(doc);
//     // printf("Before version increment: '%s'\n", content);
//     // assert(strcmp(content, "Hello, World.") != 0);
//     // free(content);

//     // printf("Incrementing version to apply changes...\n");
//     // //markdown_increment_version(doc);

//     // // Verify changes were applied correctly
//     // content = markdown_flatten(doc);
//     // printf("After version increment: '%s'\n", content);
//     // assert(strcmp(content, "FooBar") == 0);
//     // free(content);

//     markdown_free(doc);
// }

// void test_foobar_helloworld(void)
// {
//     printf("=== FOOBAR AND HELLOWORLD TEST ===\n\n");

//     // Test 1: FooBar scenario - Delete entire string and insert new content
//     printf("Test 1: Delete content and insert Foo + Bar\n");

//     document *doc = markdown_init();
//     assert(doc != NULL);

//     // Add initial content
//     assert(markdown_insert(doc, 0, 0, "Hello, World.") == 0);
//     printf("Initial content: 'Hello, World.'\n");

//     assert(markdown_heading(doc, 0, 2, 0) == 0);
//     printf("heading input\n");


//     // Apply changes to solidify initial content
//     markdown_increment_version(doc);

//     char *content = markdown_flatten(doc);
//     printf("After initial insert: '%s'\n", content);
//     //assert(strcmp(content, "Hello, World.") == 0);
//     free(content);

//     // Delete the entire content
//     // assert(markdown_delete(doc, 1, 0, 13) == 0);
//     // printf("Deleted 'Hello, World.' (13 chars)\n");
//     // // Insert Bar at position 0 (beginning of document)
//     // assert(markdown_insert(doc, 1, 2, "Bar") == 0);
//     // printf("Inserted 'Bar' at position 0\n");

//     // // Insert Foo at position 0 (before Bar)
//     // assert(markdown_insert(doc, 1, 1, "Foo") == 0);
//     // printf("Inserted 'Foo' at position 0\n");

//     // // Verify changes aren't applied yet
//     // content = markdown_flatten(doc);
//     // printf("Before version increment: '%s'\n", content);
//     // assert(strcmp(content, "Hello, World.") == 0);
//     // free(content);

//     // printf("Incrementing version to apply changes...\n");
//     // markdown_increment_version(doc);

//     // // Verify changes were applied correctly
//     // content = markdown_flatten(doc);
//     // printf("After version increment: '%s'\n", content);
//     // assert(strcmp(content, "FooBar") == 0);
//     // free(content);

//     markdown_free(doc);
// }


// int main (void){
//     test_foobar_helloworld();
// }