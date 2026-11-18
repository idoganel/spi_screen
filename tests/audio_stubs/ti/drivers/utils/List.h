#ifndef AUDIO_LIST_STUB_H
#define AUDIO_LIST_STUB_H
typedef struct List_Elem { struct List_Elem *next, *prev; } List_Elem;
typedef struct { List_Elem *head, *tail; } List_List;
void List_clearList(List_List *list);
List_Elem *List_get(List_List *list);
List_Elem *List_prev(List_Elem *elem);
void List_remove(List_List *list, List_Elem *elem);
void List_put(List_List *list, List_Elem *elem);
#endif
