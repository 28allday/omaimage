/* Defensive access to the codec's descriptor JSON, including retained XCF
 * parasites. A malformed field must not trigger a GLib critical. */
static inline JsonNode *psd_json_member(JsonObject *object,const char *key)
{return object && json_object_has_member(object,key) ? json_object_get_member(object,key) : NULL;}
static inline const char *psd_json_string(JsonObject *object,const char *key)
{
  JsonNode *node=psd_json_member(object,key);
  return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node)==G_TYPE_STRING ? json_node_get_string(node) : NULL;
}
static inline JsonArray *psd_json_array(JsonObject *object,const char *key)
{
  JsonNode *node=psd_json_member(object,key);
  return node && JSON_NODE_HOLDS_ARRAY(node) ? json_node_get_array(node) : NULL;
}
static inline JsonObject *psd_json_object_at(JsonArray *array,guint index)
{
  if(!array || index>=json_array_get_length(array))return NULL;
  JsonNode *node=json_array_get_element(array,index);
  return node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
}
static inline gboolean psd_json_is_number(JsonObject *object,const char *key)
{
  JsonNode *node=psd_json_member(object,key);
  if(!node || !JSON_NODE_HOLDS_VALUE(node))return FALSE;
  GType type=json_node_get_value_type(node);return type==G_TYPE_DOUBLE || type==G_TYPE_INT64;
}
static inline double psd_json_number(JsonObject *object,const char *key)
{return psd_json_is_number(object,key) ? json_node_get_double(psd_json_member(object,key)) : NAN;}
