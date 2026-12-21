// The conversation search text, shared by the sidebar's Search conversations box and the
// Conversations screen, so what is typed in the sidebar filters the list shown there.
class ConversationSearch {
  query = $state('');
}

export const conversationSearch = new ConversationSearch();
