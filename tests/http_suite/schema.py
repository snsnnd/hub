import datetime
import re
import urllib.parse
import uuid


class SchemaAssertions(object):
    @classmethod
    def resolve(cls, value):
        while "$ref" in value:
            reference = value["$ref"]
            if not reference.startswith("#/"):
                raise AssertionError("Only local OpenAPI references are supported")
            value = cls.spec
            for component in reference[2:].split("/"):
                value = value[component]
        return value

    @classmethod
    def validate_schema(cls, value, schema):
        schema = cls.resolve(schema)
        if value is None and schema.get("nullable"):
            return
        kind = schema.get("type")
        if kind == "object":
            if not isinstance(value, dict):
                raise AssertionError("Expected an object: " + repr(value))
            missing = set(schema.get("required", [])) - value.keys()
            if missing:
                raise AssertionError("Missing response fields: " + repr(missing))
            properties = schema.get("properties", {})
            if schema.get("additionalProperties") is False:
                extra = value.keys() - properties.keys()
                if extra:
                    raise AssertionError("Unexpected response fields: " + repr(extra))
            for key, field in properties.items():
                if key in value:
                    cls.validate_schema(value[key], field)
        elif kind == "array":
            if not isinstance(value, list):
                raise AssertionError("Expected an array")
            if len(value) > schema.get("maxItems", len(value)):
                raise AssertionError("Too many response items")
            for item in value:
                cls.validate_schema(item, schema["items"])
        elif kind == "string":
            if not isinstance(value, str):
                raise AssertionError("Expected a string: " + repr(value))
            if len(value) < schema.get("minLength", 0) or len(value) > schema.get("maxLength", len(value)):
                raise AssertionError("Response string has invalid length")
            byte_length = len(value.encode("utf-8"))
            if byte_length < schema.get("x-minUtf8Bytes", 0) or byte_length > schema.get("x-maxUtf8Bytes", byte_length):
                raise AssertionError("Response string has invalid UTF-8 byte length")
            if "pattern" in schema and not re.search(schema["pattern"], value):
                raise AssertionError("Response string does not match pattern")
            if schema.get("format") == "uuid":
                uuid.UUID(value)
            if schema.get("format") == "date-time":
                timestamp = datetime.datetime.fromisoformat(value.replace("Z", "+00:00"))
                if timestamp.tzinfo is None:
                    raise AssertionError("Timestamp is not timezone-aware")
        elif kind == "integer":
            if isinstance(value, bool) or not isinstance(value, int):
                raise AssertionError("Expected an integer")
            if value < schema.get("minimum", value):
                raise AssertionError("Integer is below minimum")
        elif kind == "boolean":
            if not isinstance(value, bool):
                raise AssertionError("Expected a boolean")
        if "enum" in schema and value not in schema["enum"]:
            raise AssertionError("Response enum value is invalid")

    @classmethod
    def operation(cls, method, path):
        route = urllib.parse.urlsplit(path).path
        for template, path_item in cls.spec["paths"].items():
            pattern = re.sub(r"\{[^}]+\}", "[^/]+", template)
            if re.fullmatch(pattern, route) and method.lower() in path_item:
                return path_item[method.lower()]
        raise AssertionError("Actual route is not declared in OpenAPI: " + method + " " + route)
