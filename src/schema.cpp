#include "schema.hpp"
#include "rule_factory/rule_factory.hpp"
#include "schema_registry.hpp"
#include "util.hpp"

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/core/memory.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

using namespace godot;

bool Schema::default_format_assertion = false;

void Schema::_bind_methods() {
	// Bind enum
	BIND_ENUM_CONSTANT(SCHEMA_SCALAR);
	BIND_ENUM_CONSTANT(SCHEMA_OBJECT);
	BIND_ENUM_CONSTANT(SCHEMA_ARRAY);

	// Tree navigation methods
	ClassDB::bind_method(D_METHOD("is_root"), &Schema::is_root);
	ClassDB::bind_method(D_METHOD("get_root"), &Schema::get_root);

	ClassDB::bind_method(D_METHOD("get_id"), &Schema::get_id);
	ClassDB::bind_method(D_METHOD("get_schema_url"), &Schema::get_schema_url);
	ClassDB::bind_method(D_METHOD("get_title"), &Schema::get_title);
	ClassDB::bind_method(D_METHOD("get_comment"), &Schema::get_comment);

	ClassDB::bind_method(D_METHOD("get_schema_type"), &Schema::get_schema_type);
	ClassDB::bind_method(D_METHOD("get_schema_type_name"), &Schema::get_schema_type_name);
	ClassDB::bind_method(D_METHOD("is_object"), &Schema::is_object);
	ClassDB::bind_method(D_METHOD("is_array"), &Schema::is_array);
	ClassDB::bind_method(D_METHOD("is_scalar"), &Schema::is_scalar);

	ClassDB::bind_method(D_METHOD("has_children"), &Schema::has_children);
	ClassDB::bind_method(D_METHOD("get_child_count"), &Schema::get_child_count);
	ClassDB::bind_method(D_METHOD("get_child_keys"), &Schema::get_child_keys);
	ClassDB::bind_method(D_METHOD("has_child", "key"), &Schema::has_child);
	ClassDB::bind_method(D_METHOD("get_child", "key"), &Schema::get_child);
	ClassDB::bind_method(D_METHOD("get_at_path", "path"), &Schema::get_at_path);

	ClassDB::bind_method(D_METHOD("get_item_schema", "index"), &Schema::get_item_schema);
	ClassDB::bind_method(D_METHOD("get_item_schemas"), &Schema::get_item_schemas);
	ClassDB::bind_method(D_METHOD("get_item_count"), &Schema::get_item_count);
	ClassDB::bind_method(D_METHOD("get_schema_definition"), &Schema::get_schema_definition);
	ClassDB::bind_method(D_METHOD("has_custom_metadata", "key"), &Schema::has_custom_metadata);
	ClassDB::bind_method(D_METHOD("get_custom_metadata", "key"), &Schema::get_custom_metadata);
	ClassDB::bind_method(D_METHOD("set_custom_metadata", "key", "value"), &Schema::set_custom_metadata);

	ClassDB::bind_method(D_METHOD("is_valid"), &Schema::is_valid);
	ClassDB::bind_method(D_METHOD("validate", "data"), &Schema::validate);
	ClassDB::bind_method(D_METHOD("get_compile_errors"), &Schema::get_compile_errors);
	ClassDB::bind_method(D_METHOD("get_compile_error_summary"), &Schema::get_compile_error_summary);

	ClassDB::bind_method(D_METHOD("set_assert_format", "enabled"), &Schema::set_assert_format);
	ClassDB::bind_method(D_METHOD("is_assert_format"), &Schema::is_assert_format);

	ClassDB::bind_static_method("Schema", D_METHOD("set_default_format_assertion", "enabled"), &Schema::set_default_format_assertion);
	ClassDB::bind_static_method("Schema", D_METHOD("is_default_format_assertion"), &Schema::is_default_format_assertion);

	ClassDB::bind_static_method("Schema", D_METHOD("build_schema", "schema_dict", "validate_against_meta", "assert_format"), &Schema::build_schema, DEFVAL(false), DEFVAL(false));
	ClassDB::bind_static_method("Schema", D_METHOD("register_schema", "schema", "id"), &Schema::register_schema, DEFVAL(""));
	ClassDB::bind_static_method("Schema", D_METHOD("is_schema_registered", "id"), &Schema::is_schema_registered);
	ClassDB::bind_static_method("Schema", D_METHOD("get_schema_from_registry", "id"), &Schema::get_schema_from_registry);
	ClassDB::bind_static_method("Schema", D_METHOD("unregister_schema", "id"), &Schema::unregister_schema);
	ClassDB::bind_static_method("Schema", D_METHOD("clear_registry", "preserve_metaschemas"), &Schema::clear_registry, DEFVAL(true));
	ClassDB::bind_static_method("Schema", D_METHOD("load_from_json", "json_string", "validate_against_meta", "assert_format"), &Schema::load_from_json, DEFVAL(false), DEFVAL(false));
	ClassDB::bind_static_method("Schema", D_METHOD("load_from_json_file", "path", "validate_against_meta", "assert_format"), &Schema::load_from_json_file, DEFVAL(false), DEFVAL(false));

	// BIND_VIRTUAL_METHOD(Schema, _to_string);
}

namespace godot {
extern const int MAX_VALIDATION_DEPTH = 50; // Reasonable limit
} // namespace godot

Schema::Schema() {
	schema_type = SchemaType::SCHEMA_SCALAR;
	is_compiled = false;
	compilation_mutex = Ref<Mutex>(memnew(Mutex));
	root_schema = nullptr;
}

void Schema::init(const Dictionary &schema_dict, Schema *p_root_schema, const StringName &p_schema_path, const String &parent_base_uri, const bool p_assert_format, const bool validate_against_meta) {
	schema_type = SchemaType::SCHEMA_OBJECT;
	schema_path = "";
	is_compiled = false;
	assert_format = p_assert_format || (p_root_schema != nullptr ? p_root_schema->is_assert_format() : false);
	if (compilation_mutex.is_null()) {
		compilation_mutex = Ref<Mutex>(memnew(Mutex));
	}
	root_schema = p_root_schema;

	if (validate_against_meta) {
		Ref<Schema> meta_schema = SchemaRegistry::get_singleton().get_schema("https://json-schema.org/draft/2020-12/schema");
		if (meta_schema.is_null()) {
			UtilityFunctions::push_error("Meta-schema \"https://json-schema.org/draft/2020-12/schema\" not registered; cannot validate schema definition");
			is_compiled = true;
			return; // Don't construct children or attempt compilation
		}

		Ref<SchemaValidationResult> validation_result = meta_schema->validate(schema_dict);

		if (validation_result->has_errors()) {
			// Convert meta-validation errors to compilation errors
			for (int i = 0; i < validation_result->error_count(); i++) {
				String message = validation_result->get_error_message(i);
				PackedStringArray path_parts = validation_result->get_error_path_array(i);
				compile_errors.emplace_back(vformat("Meta-schema validation failed: %s", message), path_parts);
			}

			is_compiled = true;
			return; // Don't construct children or attempt compilation
		}
	}

	schema_definition = schema_dict;
	schema_type = detect_schema_type(schema_dict);
	schema_path = p_schema_path;

	if (p_root_schema != nullptr) {
		root_schema = p_root_schema->get_root_ptr();
	}

	if (schema_dict.has("$schema") && SchemaUtil::is_string(schema_dict["$schema"])) {
		schema_url = schema_dict["$schema"];
	}

	String effective_url = schema_url;
	if (effective_url.is_empty() && p_root_schema != nullptr) {
		effective_url = p_root_schema->get_schema_url();
	}
	bool is_draft7 = effective_url.contains("draft-07") || effective_url.contains("draft7");

	bool ignore_sibling_id = is_draft7 && schema_dict.has("$ref");

	if (!ignore_sibling_id && schema_dict.has("$id") && SchemaUtil::is_string(schema_dict["$id"])) {
		String raw_id = schema_dict["$id"];
		if (raw_id.begins_with("#")) {
			// Plain name fragment identifier / anchor in Draft 7
			anchor = raw_id.substr(1);
			register_anchor(anchor, this);
			base_uri = parent_base_uri;
			resource_root = p_root_schema != nullptr ? p_root_schema->get_resource_root_ptr() : this;
		} else {
			int hash_pos = raw_id.find("#");
			if (hash_pos != -1 && hash_pos < raw_id.length() - 1 && !raw_id.substr(hash_pos + 1).begins_with("/")) {
				// URI with anchor fragment like "foo.json#bar"
				String uri_part = raw_id.substr(0, hash_pos);
				anchor = raw_id.substr(hash_pos + 1);
				register_anchor(anchor, this);
				schema_id = SchemaUtil::resolve_uri(parent_base_uri, uri_part);
				base_uri = schema_id;
				resource_root = this;
			} else {
				schema_id = SchemaUtil::resolve_uri(parent_base_uri, raw_id);
				base_uri = schema_id;
				resource_root = this;
			}
		}
	} else {
		base_uri = parent_base_uri;
		resource_root = p_root_schema != nullptr ? p_root_schema->get_resource_root_ptr() : this;
	}

	if (schema_dict.has("title") && SchemaUtil::is_string(schema_dict["title"])) {
		title = schema_dict["title"];
	}

	if (schema_dict.has("description") && SchemaUtil::is_string(schema_dict["description"])) {
		description = schema_dict["description"];
	}

	if (schema_dict.has("$comment") && SchemaUtil::is_string(schema_dict["$comment"])) {
		comment = schema_dict["$comment"];
	}

	if (schema_dict.has("$anchor") && SchemaUtil::is_string(schema_dict["$anchor"])) {
		anchor = schema_dict["$anchor"];
		register_anchor(anchor, this);
	}

	if (schema_dict.has("$dynamicAnchor") && SchemaUtil::is_string(schema_dict["$dynamicAnchor"])) {
		dynamic_anchor = schema_dict["$dynamicAnchor"];
		register_dynamic_anchor(dynamic_anchor, this);
	}

	construct_children(schema_dict);
}

Schema::~Schema() {
#ifdef GODOT_SCHEMA_DEBUG
	if (!schema_id.is_empty()) {
		UtilityFunctions::print_verbose(vformat("Schema: Freeing %s", schema_id));
	}
#endif
}

Ref<Schema> Schema::build_schema(const Dictionary &schema_dict, bool validate_against_meta, bool assert_format) {
	Ref<Schema> schema;
	schema.instantiate();
	schema->init(schema_dict, nullptr, "", "", assert_format, validate_against_meta);

	// Auto-register if $id is present
	if (schema.is_valid() && !schema->schema_id.is_empty()) {
		register_schema(schema);
	}

	// Auto-register any subschemas with $id
	if (schema.is_valid()) {
		register_subschemas(schema);
	}

	schema->compile();
	if (schema->compile_errors.size() > 0) {
		UtilityFunctions::push_error("Building schema failed:\n", schema->get_compile_error_summary());
	}

	return schema;
}

void Schema::register_subschemas(const Ref<Schema> &schema) {
	if (!schema.is_valid()) {
		return;
	}

	for (const auto &pair : schema->children) {
		Ref<Schema> child = pair.second;
		if (child.is_valid()) {
			if (!child->schema_id.is_empty()) {
				register_schema(child);
			}
			register_subschemas(child);
		}
	}
}

bool Schema::register_schema(const Ref<Schema> &schema, const StringName &id) {
	if (!schema.is_valid()) {
		UtilityFunctions::push_error("Cannot register null Schema");
		return false;
	}

	// Determine the registration ID
	StringName registration_id = id;

	if (registration_id.is_empty()) {
		// Try to extract from Schema's $id
		registration_id = schema->schema_id;

		if (registration_id.is_empty()) {
			UtilityFunctions::push_error("Schema has no $id and no explicit ID provided for registration");
			return false;
		}
	} else if (!schema->schema_id.is_empty() && schema->schema_id != registration_id) {
		// Warn if explicit ID conflicts with $id
		UtilityFunctions::push_warning(vformat("Registering Schema with ID '%s' but Schema has $id '%s' - this may cause reference resolution issues", registration_id, schema->schema_id));
	}

	bool result = SchemaRegistry::get_singleton().register_schema(registration_id, schema);
	// If registration ID ends with '#', also register without the trailing '#'
	String reg_str = String(registration_id);
	if (reg_str.ends_with("#") && reg_str.length() > 1) {
		String clean_str = reg_str.substr(0, reg_str.length() - 1);
		SchemaRegistry::get_singleton().register_schema(clean_str, schema);
	}
	return result;
}

bool Schema::is_schema_registered(const StringName &id) {
	return SchemaRegistry::get_singleton().has_schema(id);
}

Ref<Schema> Schema::get_schema_from_registry(const StringName &id) {
	return SchemaRegistry::get_singleton().get_schema(id);
}

bool Schema::unregister_schema(const StringName &id) {
	return SchemaRegistry::get_singleton().unregister_schema(id);
}

void Schema::clear_registry(bool preserve_metaschemas) {
	if (preserve_metaschemas) {
		SchemaRegistry::get_singleton().clear_user_schemas();
	} else {
		SchemaRegistry::get_singleton().clear();
	}
	RuleFactory::get_singleton().clear_cache();
}

Ref<Schema> Schema::load_from_json_file(const String &path, bool validate_against_meta, bool assert_format) {
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_null()) {
		UtilityFunctions::push_error(vformat("Failed to open Schema file: %s", path));
		return Ref<Schema>();
	}

	String json_text = file->get_as_text();
	file->close();

	return load_from_json(json_text, validate_against_meta, assert_format);
}

Ref<Schema> Schema::load_from_json(const String &json_string, bool validate_against_meta, bool assert_format) {
	Ref<JSON> json;
	json.instantiate();
	Error err = json->parse(json_string);

	if (err != OK) {
		UtilityFunctions::push_error(vformat("Failed to parse JSON Schema: %s at line %d", json->get_error_message(), json->get_error_line()));
		return Ref<Schema>();
	}

	Variant result = json->get_data();
	if (result.get_type() != Variant::DICTIONARY) {
		UtilityFunctions::push_error("JSON Schema root must be an object");
		return Ref<Schema>();
	}

	return build_schema(result.operator Dictionary(), validate_against_meta, assert_format);
}

void Schema::compile() {
	if (is_compiled) {
		return; // Already compiled
	}

	if (compilation_mutex.is_valid()) {
		compilation_mutex->lock();
		if (is_compiled) {
			compilation_mutex->unlock();
			return; // Already compiled
		}
		compilation_mutex->unlock();
	}

	// Let RuleFactory handle the compilation
	Ref<Schema> ref = (const_cast<Schema *>(this));
	RuleFactory::get_singleton().create_rules(ref);
}

Schema::SchemaType Schema::detect_schema_type(const Dictionary &dict) const {
	// Check explicit type declaration
	Variant type_var = dict.get("type", Variant());
	if (SchemaUtil::is_string(type_var)) {
		String type_str = type_var.operator String();
		if (type_str == "array") {
			return SchemaType::SCHEMA_ARRAY;
		} else if (type_str == "object") {
			return SchemaType::SCHEMA_OBJECT;
		}
	} else if (type_var.get_type() == Variant::ARRAY) {
		Array type_array = type_var.operator Array();
		for (int i = 0; i < type_array.size(); i++) {
			if (SchemaUtil::is_string(type_array[i])) {
				String type_str = type_array[i].operator String();
				if (type_str == "array") {
					return SchemaType::SCHEMA_ARRAY;
				} else if (type_str == "object") {
					return SchemaType::SCHEMA_OBJECT;
				}
			}
		}
	}

	// Check for array-specific keywords
	if (dict.has("items") || dict.has("minItems") || dict.has("maxItems") || dict.has("uniqueItems") ||
			dict.has("additionalItems") || dict.has("contains") || dict.has("prefixItems") ||
			dict.has("unevaluatedItems")) {
		return SchemaType::SCHEMA_ARRAY;
	}

	// Check for object-specific keywords
	if (dict.has("properties") || dict.has("required") || dict.has("additionalProperties") ||
			dict.has("patternProperties") || dict.has("minProperties") || dict.has("maxProperties") ||
			dict.has("dependencies") || dict.has("propertyNames") || dict.has("dependentRequired") ||
			dict.has("dependentSchemas") || dict.has("unevaluatedProperties")) {
		return SchemaType::SCHEMA_OBJECT;
	}

	// Logical schemas
	if (dict.has("allOf") || dict.has("anyOf") || dict.has("oneOf") || dict.has("not") || dict.has("if") ||
			dict.has("then") || dict.has("else")) {
		return SchemaType::SCHEMA_LOGICAL;
	}

	// Default to scalar for string, number, boolean constraints
	return SchemaType::SCHEMA_SCALAR;
}

Variant Schema::variant_to_schema_dict(const Variant &value) const {
	Dictionary child_dict;

	switch (value.get_type()) {
		case Variant::DICTIONARY:
			// Full Schema object - use as-is
			return value;

		case Variant::STRING: {
			// Handle shorthand like "string" -> {"type": "string"}
			String type_str = value.operator String();
			child_dict["type"] = type_str;
			return child_dict;
		}

		case Variant::BOOL: {
			// Handle boolean schemas
			bool bool_val = value.operator bool();
			if (bool_val) {
				// true Schema - allow anything (empty Schema)
				return Dictionary();
			} else {
				// false Schema - allow nothing
				child_dict["not"] = Dictionary();
				return child_dict;
			}
		}

		case Variant::ARRAY: {
			// Array could be a type array like ["string", "number"]
			Array arr = value.operator Array();
			child_dict["type"] = arr;
			return child_dict;
		}

		case Variant::NIL:
			// null -> allow null type
			child_dict["type"] = "null";
			return child_dict;

		case Variant::INT:
		case Variant::FLOAT: {
			// Numeric value -> const constraint
			child_dict["const"] = value;
			return child_dict;
		}

		default:
			// Unsupported type - return null to indicate failure
			return Variant();
	}
}

void Schema::add_compile_error(const String error_message) {
	compile_errors.push_back(SchemaCompileError(error_message, PackedStringArray(schema_path.split("/"))));
}

void Schema::construct_children(const Dictionary &dict) {
	// ========== OBJECT SCHEMAS ==========
	if (schema_type == SchemaType::SCHEMA_OBJECT) {
		// Handle object properties - meta-schema already validated structure
		if (dict.has("properties")) {
			Dictionary properties = dict["properties"].operator Dictionary();
			Array keys = properties.keys();

			for (int i = 0; i < keys.size(); i++) {
				StringName key = keys[i];
				Variant value = properties[key];

				// Convert to Schema dict - meta-schema already validated this will work
				Dictionary child_dict = variant_to_schema_dict(value);
				StringName child_key = vformat("properties/%s", key);
				create_schema_child(child_dict, child_key);
			}
		}

		create_schema_child_if_exists(dict, "propertyNames");

		if (dict.has("patternProperties")) {
			Dictionary pattern_properties = dict["patternProperties"].operator Dictionary();
			Array patterns = pattern_properties.keys();

			for (int i = 0; i < patterns.size(); i++) {
				String pattern = patterns[i].operator String();
				Variant schema_dict_var = variant_to_schema_dict(pattern_properties[patterns[i]]);
				if (schema_dict_var.get_type() == Variant::DICTIONARY) {
					Dictionary pattern_schema = schema_dict_var.operator Dictionary();
					StringName child_key = vformat("patternProperties/%s", pattern);
					create_schema_child(pattern_schema, child_key);
				}
			}
		}

		create_schema_child_if_exists(dict, "additionalProperties");

		// Dependencies - only handle Schema dependencies
		if (dict.has("dependencies")) {
			Dictionary dependencies = dict["dependencies"].operator Dictionary();
			Array dep_keys = dependencies.keys();

			for (int i = 0; i < dep_keys.size(); i++) {
				String dep_name = dep_keys[i].operator String();
				Variant dep_value = dependencies[dep_keys[i]];

				if (dep_value.get_type() == Variant::DICTIONARY || dep_value.get_type() == Variant::BOOL) {
					Variant schema_dict_var = variant_to_schema_dict(dep_value);
					if (schema_dict_var.get_type() == Variant::DICTIONARY) {
						Dictionary dep_schema = schema_dict_var.operator Dictionary();
						StringName child_key = vformat("dependencies/%s", dep_name);
						create_schema_child(dep_schema, child_key);
					}
				}
			}
		}

		// dependentSchemas - Draft 2020-12
		if (dict.has("dependentSchemas")) {
			Dictionary dependent_schemas = dict["dependentSchemas"].operator Dictionary();
			Array keys = dependent_schemas.keys();

			for (int i = 0; i < keys.size(); i++) {
				String dep_name = keys[i].operator String();
				Variant dep_value = dependent_schemas[keys[i]];

				Variant schema_dict_var = variant_to_schema_dict(dep_value);
				if (schema_dict_var.get_type() == Variant::DICTIONARY) {
					Dictionary dep_schema = schema_dict_var.operator Dictionary();
					StringName child_key = vformat("dependentSchemas/%s", dep_name);
					create_schema_child(dep_schema, child_key);
				}
			}
		}

		create_schema_child_if_exists(dict, "unevaluatedProperties");
	}

	// ========== ARRAY SCHEMAS ==========
	else if (schema_type == SchemaType::SCHEMA_ARRAY) {
		if (dict.has("prefixItems")) {
			Variant prefix_items_var = dict["prefixItems"];

			if (prefix_items_var.get_type() == Variant::ARRAY) {
				// Array of schemas (tuple validation)
				Array schemas_array = prefix_items_var.operator Array();
				for (int64_t i = 0; i < schemas_array.size(); i++) {
					Variant schema_item = schemas_array[i];
					Variant schema_dict_var = variant_to_schema_dict(schema_item);
					if (schema_dict_var.get_type() == Variant::DICTIONARY) {
						Dictionary schema_dict = schema_dict_var.operator Dictionary();
						StringName child_key = vformat("prefixItems/%d", i);
						Ref<Schema> schema_node = create_schema_child(schema_dict, child_key);
						item_schemas.push_back(schema_node);
					}
				}
			}
		}

		if (dict.has("items")) {
			Variant items_var = dict["items"];

			if (items_var.get_type() == Variant::ARRAY) {
				// Array of schemas (tuple validation)
				Array schemas_array = items_var.operator Array();
				for (int64_t i = 0; i < schemas_array.size(); i++) {
					Variant schema_item = schemas_array[i];
					Variant schema_dict_var = variant_to_schema_dict(schema_item);
					if (schema_dict_var.get_type() == Variant::DICTIONARY) {
						Dictionary schema_dict = schema_dict_var.operator Dictionary();
						StringName child_key = vformat("items/%d", i);
						Ref<Schema> schema_node = create_schema_child(schema_dict, child_key);
						item_schemas.push_back(schema_node);
					}
				}
			} else {
				Variant item_schema_dict = variant_to_schema_dict(items_var);
				if (item_schema_dict.get_type() == Variant::DICTIONARY) {
					Dictionary item_schema = item_schema_dict.operator Dictionary();
					StringName child_key = "items";
					Ref<Schema> item_node = create_schema_child(item_schema, child_key);
					item_schemas.push_back(item_node);
				}
			}
		}

		create_schema_child_if_exists(dict, "additionalItems");
		create_schema_child_if_exists(dict, "contains");
		create_schema_child_if_exists(dict, "unevaluatedItems");
	}

	// ========== LOGICAL COMPOSITION ==========
	create_logical_children(dict, "allOf");
	create_logical_children(dict, "anyOf");
	create_logical_children(dict, "oneOf");
	create_schema_child_if_exists(dict, "not");

	// ========== CONDITIONAL SCHEMAS ==========
	create_schema_child_if_exists(dict, "if");
	create_schema_child_if_exists(dict, "then");
	create_schema_child_if_exists(dict, "else");

	// ========== SCHEMA DEFINITIONS ==========
	create_definitions_children(dict, "definitions");
	create_definitions_children(dict, "$defs");
}

Ref<Schema> Schema::create_schema_child(const Dictionary &child_schema, const StringName &child_key) {
	StringName child_path = vformat("%s/%s", schema_path, child_key);
	Ref<Schema> child_node;
	child_node.instantiate();
	child_node->init(child_schema, this, child_path, this->base_uri, this->assert_format, false);
	children[child_key] = child_node;
	return child_node;
}

void Schema::create_schema_child_if_exists(const Dictionary &dict, const StringName &key) {
	if (dict.has(key)) {
		Variant value = dict[key];
		Variant schema_dict_var = variant_to_schema_dict(value);
		if (schema_dict_var.get_type() == Variant::DICTIONARY) {
			Dictionary child_schema = schema_dict_var.operator Dictionary();
			create_schema_child(child_schema, key);
		}
	}
}

void Schema::create_logical_children(const Dictionary &dict, const StringName &key) {
	if (dict.has(key)) {
		Array array = dict[key].operator Array();
		for (int64_t i = 0; i < array.size(); i++) {
			Variant sub_schema_dict_var = variant_to_schema_dict(array[i]);
			if (sub_schema_dict_var.get_type() == Variant::DICTIONARY) {
				Dictionary sub_schema_dict = sub_schema_dict_var.operator Dictionary();
				StringName child_key = vformat("%s/%d", key, i);
				create_schema_child(sub_schema_dict, child_key);
			}
		}
	}
}

void Schema::create_definitions_children(const Dictionary &dict, const StringName &key) {
	if (dict.has(key)) {
		Dictionary definitions = dict[key].operator Dictionary();
		Array def_keys = definitions.keys();

		for (int i = 0; i < def_keys.size(); i++) {
			String def_name = def_keys[i].operator String();
			Variant def_value = definitions[def_keys[i]];

			Variant schema_dict_var = variant_to_schema_dict(def_value);
			if (schema_dict_var.get_type() == Variant::DICTIONARY) {
				Dictionary def_schema = schema_dict_var.operator Dictionary();
				StringName child_key = vformat("%s/%s", key, def_name);
				create_schema_child(def_schema, child_key);
			}
		}
	}
}

static bool remote_ref_warned = false;

static void warn_remote_ref_once(const String &uri) {
	if (!remote_ref_warned) {
		remote_ref_warned = true;
		UtilityFunctions::push_warning(vformat("Schema: Remote schema reference '%s' is not supported. Pre-load or register schemas locally with Schema.register_schema(). If you would like remote schema fetching supported, please open an issue at https://github.com/fimbul-works/gdschema/issues", uri));
	}
}

Ref<Schema> Schema::resolve_reference(const String &reference_uri) const {
	String uri = reference_uri.strip_edges();

	if (uri.is_empty()) {
		return Ref<Schema>();
	}

	// Handle different reference formats
	if (uri == "#") {
		// Root of current resource
		return get_resource_root();
	}

	if (uri.begins_with("#/")) {
		// JSON Pointer within current resource
		String pointer = uri.substr(1); // Remove the '#'
		String normalized = normalize_json_pointer(pointer);
		Ref<Schema> res = get_resource_root()->get_at_path(normalized);
		if (!res.is_valid() && get_resource_root() != get_root()) {
			res = get_root()->get_at_path(normalized);
		}
		return res;
	}

	if (uri.begins_with("#")) {
		// Fragment identifier
		String fragment = uri.substr(1);

		if (fragment.is_empty()) {
			return get_resource_root();
		}

		if (!fragment.begins_with("/")) {
			// Anchor reference
			Ref<Schema> anchor_res = get_resource_root()->get_by_anchor(fragment);
			if (!anchor_res.is_valid() && get_resource_root() != get_root()) {
				anchor_res = get_root()->get_by_anchor(fragment);
			}
			if (anchor_res.is_valid()) {
				return anchor_res;
			}
		}
		// Fallback for malformed JSON Pointer
		String normalized = normalize_json_pointer(fragment);
		Ref<Schema> res = get_resource_root()->get_at_path(normalized);
		if (!res.is_valid() && get_resource_root() != get_root()) {
			res = get_root()->get_at_path(normalized);
		}
		return res;
	}

	// Resolve the reference URI against this schema's base_uri if relative
	String target_uri = SchemaUtil::resolve_uri(this->base_uri, uri);

	// External / Canonical reference - check if it contains fragment
	int fragment_pos = target_uri.find("#");
	if (fragment_pos != -1) {
		// External reference with fragment: "schema-id#/path"
		String schema_id_str = target_uri.substr(0, fragment_pos);
		String fragment = target_uri.substr(fragment_pos + 1);

		// Get external Schema from registry or current document
		Ref<Schema> external_schema;
		if (get_root()->schema_id == schema_id_str) {
			external_schema = get_root();
		} else if (get_resource_root()->schema_id == schema_id_str) {
			external_schema = get_resource_root();
		} else {
			external_schema = SchemaRegistry::get_singleton().get_schema(schema_id_str);
			if (!external_schema.is_valid()) {
				external_schema = SchemaRegistry::get_singleton().get_schema(target_uri);
			}
			if (!external_schema.is_valid() && target_uri != uri) {
				int orig_frag_pos = uri.find("#");
				if (orig_frag_pos != -1) {
					String orig_schema_id = uri.substr(0, orig_frag_pos);
					external_schema = SchemaRegistry::get_singleton().get_schema(orig_schema_id);
				}
			}
		}

		if (!external_schema.is_valid()) {
			if (schema_id_str.begins_with("http://") || schema_id_str.begins_with("https://")) {
				warn_remote_ref_once(schema_id_str);
			} else {
				UtilityFunctions::push_error(vformat("External Schema not found: %s", schema_id_str));
			}
			return Ref<Schema>();
		}

		if (fragment.is_empty()) {
			return external_schema; // Root of external Schema
		}

		if (fragment.begins_with("/")) {
			// JSON Pointer in external Schema
			String normalized = normalize_json_pointer(fragment);
			return external_schema->get_at_path(normalized);
		} else {
			// Anchor reference in external Schema
			Ref<Schema> anchor_res = external_schema->get_resource_root()->get_by_anchor(fragment);
			if (!anchor_res.is_valid() && external_schema->get_resource_root() != external_schema->get_root()) {
				anchor_res = external_schema->get_root()->get_by_anchor(fragment);
			}
			if (anchor_res.is_valid()) {
				return anchor_res;
			}
			return external_schema->get_at_path(normalize_json_pointer(fragment));
		}
	} else {
		// Pure reference (whole document)
		if (get_root()->schema_id == target_uri) {
			return get_root();
		}
		if (get_resource_root()->schema_id == target_uri) {
			return get_resource_root();
		}
		Ref<Schema> res = SchemaRegistry::get_singleton().get_schema(target_uri);
		if (!res.is_valid() && target_uri != uri) {
			res = SchemaRegistry::get_singleton().get_schema(uri);
		}
		if (!res.is_valid() && (target_uri.begins_with("http://") || target_uri.begins_with("https://") || uri.begins_with("http://") || uri.begins_with("https://"))) {
			String remote_uri = target_uri.begins_with("http") ? target_uri : uri;
			warn_remote_ref_once(remote_uri);
		}
		return res;
	}
}

Ref<Schema> Schema::resolve_dynamic_reference(const String &uri, const ValidationContext &context) const {
	// 1. Check if uri has an anchor fragment (e.g. "#items" or "extended#meta")
	int fragment_pos = uri.find("#");
	if (fragment_pos == -1) {
		return resolve_reference(uri);
	}

	String fragment = uri.substr(fragment_pos + 1);
	if (fragment.is_empty() || fragment.begins_with("/")) {
		// Not a plain anchor name - behaves identically to $ref
		return resolve_reference(uri);
	}

	// 2. Resolve statically to find the initial target
	Ref<Schema> initial_target = resolve_reference(uri);
	if (!initial_target.is_valid()) {
		return initial_target;
	}

	// 3. Bookending: check if initial_target has a matching $dynamicAnchor
	StringName anchor_name = fragment;
	if (initial_target->dynamic_anchor != anchor_name) {
		// Initial target does not have matching $dynamicAnchor (e.g. it has normal $anchor or a different dynamic anchor)
		return initial_target;
	}

	// 4. Search dynamic scope from outermost to innermost
	const std::vector<Ref<Schema>> &scope = context.get_dynamic_scope();
	for (size_t i = 0; i < scope.size(); i++) {
		Ref<Schema> s = scope[i];
		if (!s.is_valid()) {
			continue;
		}

		Ref<Schema> dynamic_match = s->get_by_dynamic_anchor(anchor_name);
		if (dynamic_match.is_valid()) {
			return dynamic_match;
		}
	}

	return initial_target;
}

void Schema::register_anchor(const StringName &name, const Schema *schema) {
	get_resource_root()->anchor_map[name] = schema;
}

void Schema::register_dynamic_anchor(const StringName &name, const Schema *schema) {
	get_resource_root()->dynamic_anchor_map[name] = schema;
}

Ref<Schema> Schema::get_by_dynamic_anchor(const StringName &name) const {
	if (dynamic_anchor == name) {
		return Ref<Schema>(const_cast<Schema *>(this));
	}
	auto res_root = get_resource_root();
	auto it = res_root->dynamic_anchor_map.find(name);
	if (it != res_root->dynamic_anchor_map.end()) {
		return Ref<Schema>(const_cast<Schema *>(it->second));
	}
	auto root = get_root();
	if (res_root != root) {
		it = root->dynamic_anchor_map.find(name);
		if (it != root->dynamic_anchor_map.end()) {
			return Ref<Schema>(const_cast<Schema *>(it->second));
		}
	}
	return Ref<Schema>();
}

bool Schema::has_dynamic_anchor(const StringName &name) const {
	return get_by_dynamic_anchor(name).is_valid();
}

Ref<Schema> Schema::get_by_anchor(const StringName &name) const {
	if (anchor == name || dynamic_anchor == name) {
		return Ref<Schema>(const_cast<Schema *>(this));
	}

	auto res_root = get_resource_root();
	auto it = res_root->anchor_map.find(name);
	if (it != res_root->anchor_map.end()) {
		return Ref<Schema>(const_cast<Schema *>(it->second));
	}
	auto it_dyn = res_root->dynamic_anchor_map.find(name);
	if (it_dyn != res_root->dynamic_anchor_map.end()) {
		return Ref<Schema>(const_cast<Schema *>(it_dyn->second));
	}

	auto root = get_root();
	if (res_root != root) {
		it = root->anchor_map.find(name);
		if (it != root->anchor_map.end()) {
			return Ref<Schema>(const_cast<Schema *>(it->second));
		}
		it_dyn = root->dynamic_anchor_map.find(name);
		if (it_dyn != root->dynamic_anchor_map.end()) {
			return Ref<Schema>(const_cast<Schema *>(it_dyn->second));
		}
	}

	return Ref<Schema>();
}

String Schema::normalize_json_pointer(const String &pointer) {
	String clean = pointer.strip_edges();

	// Ensure it starts with "/" if not empty
	if (!clean.is_empty() && !clean.begins_with("/")) {
		clean = "/" + clean;
	}

	return clean;
}

PackedStringArray Schema::parse_json_pointer(const String &pointer) {
	PackedStringArray segments;

	if (pointer == "/") {
		return segments; // Empty array for root
	}

	String clean = pointer;
	if (clean.begins_with("/")) {
		clean = clean.substr(1); // Remove leading slash
	}

	if (clean.is_empty()) {
		return segments;
	}

	PackedStringArray raw_segments = clean.split("/");

	// Unescape each segment
	for (int i = 0; i < raw_segments.size(); i++) {
		String unescaped = unescape_json_pointer_segment(raw_segments[i]);
		segments.append(unescaped);
	}

	return segments;
}

String Schema::unescape_json_pointer_segment(const String &segment) {
	// JSON Pointer in URI fragments has percent-encoding decoded first, then ~0 and ~1
	String result = segment.uri_decode();
	result = result.replace("~1", "/");
	result = result.replace("~0", "~");
	return result;
}

Array Schema::get_child_keys() const {
	if (schema_type != SchemaType::SCHEMA_OBJECT) {
		return Array();
	}

	Array keys;
	keys.resize(children.size());

	int i = 0;
	for (const auto &pair : children) {
		keys[i++] = pair.first;
	}

	return keys;
}

Ref<Schema> Schema::get_child(const StringName &key) const {
	auto it = children.find(key);
	if (it != children.end()) {
		return it->second;
	}

	return Ref<Schema>();
}

Ref<Schema> Schema::get_at_path(const StringName &path) const {
	if (path.is_empty() || path == StringName("/")) {
		return Ref<Schema>(const_cast<Schema *>(this));
	}

	// Remove leading slash and split path
	String clean_path = path;
	if (clean_path.begins_with("/")) {
		clean_path = clean_path.substr(1);
	}

	PackedStringArray path_parts = clean_path.split("/");
	Ref<Schema> current = Ref<Schema>(const_cast<Schema *>(this));

	// Navigate through each path segment
	for (int i = 0; i < path_parts.size(); i++) {
		String part = unescape_json_pointer_segment(path_parts[i]);

		Ref<Schema> next_schema;

		StringName direct_key = StringName(part);
		next_schema = current->get_child(direct_key);

		if (!next_schema.is_valid() && i + 1 < path_parts.size()) {
			String next_part = unescape_json_pointer_segment(path_parts[i + 1]);
			StringName combined_key = StringName(vformat("%s/%s", part, next_part));
			next_schema = current->get_child(combined_key);
			if (next_schema.is_valid()) {
				i++; // Skip the next part since we consumed it
			}
		}

		if (!next_schema.is_valid()) {
			// Try prefixed versions
			StringName properties_key = StringName(vformat("properties/%s", part));
			next_schema = current->get_child(properties_key);

			if (!next_schema.is_valid()) {
				StringName defs_key = StringName(vformat("$defs/%s", part));
				next_schema = current->get_child(defs_key);
			}

			if (!next_schema.is_valid()) {
				StringName definitions_key = StringName(vformat("definitions/%s", part));
				next_schema = current->get_child(definitions_key);
			}
		}

		if (!next_schema.is_valid()) {
			return Ref<Schema>();
		}

		current = next_schema;
	}

	return current;
}

Ref<SchemaValidationResult> Schema::validate(const Variant &data) {
	if (!is_compiled) {
		compile();
	}

	ValidationContext context(this);
	context.push_dynamic_scope(Ref<Schema>(this));

	if (!is_valid()) {
		for (const auto &error : compile_errors) {
			context.add_error(error.message, error.get_path_string());
		}
		return SchemaValidationResult::from_context(context);
	}

	if (!rules) {
		context.add_error("Schema not compiled");
		return SchemaValidationResult::from_context(context);
	}

	rules->validate(data, context);
	return SchemaValidationResult::from_context(context);
}

Ref<SchemaValidationResult> Schema::validate_uncompiled(const Dictionary &schema_dict) {
	ValidationContext context(this);
	if (rules) {
		rules->validate(schema_dict, context);
	}
	return SchemaValidationResult::from_context(context);
}

bool Schema::is_valid() const {
	if (is_compiled) {
		return compile_errors.empty();
	}
	if (compilation_mutex.is_valid()) {
		compilation_mutex->lock();
		bool valid = is_compiled && compile_errors.empty();
		compilation_mutex->unlock();
		return valid;
	}
	return is_compiled && compile_errors.empty();
}

void Schema::set_compilation_result(std::shared_ptr<ValidationRule> compiled_rules, std::vector<SchemaCompileError> errors) {
	if (compilation_mutex.is_valid()) {
		compilation_mutex->lock();
	}
	rules = compiled_rules;
	compile_errors = std::move(errors);
	is_compiled = true;
	if (compilation_mutex.is_valid()) {
		compilation_mutex->unlock();
		compilation_mutex.unref(); // Release Mutex to free ObjectDB memory
	}
}

Array Schema::get_compile_errors() {
	if (compile_errors.empty()) {
		return Array();
	}

	Array errors;
	for (size_t i = 0; i < compile_errors.size(); i++) {
		const auto &error = compile_errors[i];

		Dictionary error_dict;
		error_dict["path"] = error.get_path_string();
		error_dict["message"] = error.message;
		errors.append(error_dict);
	}

	return errors;
}

String Schema::get_compile_error_summary() {
	if (!is_compiled) {
		return "Schema is not compiled";
	}

	if (compile_errors.empty()) {
		return "";
	}

	String summary = vformat("Schema compilation failed with %d error(s):\n", static_cast<int64_t>(compile_errors.size()));

	for (int64_t i = 0; i < compile_errors.size(); i++) {
		const auto &error = compile_errors[i];

		summary += vformat("  [%d] ", i + 1);

		if (!error.schema_path_parts.is_empty()) {
			summary += vformat("At '%s': ", error.get_path_string());
		}

		summary += error.message;

		if (i < compile_errors.size() - 1) {
			summary += "\n";
		}
	}

	return summary;
}

String Schema::_to_string() const {
	String type_str;
	switch (schema_type) {
		case SchemaType::SCHEMA_OBJECT:
			type_str = vformat("object, %d properties", static_cast<int64_t>(get_child_count()));
			break;
		case SchemaType::SCHEMA_ARRAY:
			type_str = vformat("array, %d items", static_cast<int64_t>(get_item_count()));
			break;
		case SchemaType::SCHEMA_SCALAR:
			type_str = "scalar";
			break;
		case SchemaType::SCHEMA_LOGICAL:
			type_str = "logical";
			break;
	}

	String path_info = is_root() ? "root" : vformat("path: %s", schema_path);
	return vformat("Schema(%s, %s)", path_info, type_str);
}
