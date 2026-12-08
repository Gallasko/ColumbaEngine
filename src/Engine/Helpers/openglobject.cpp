#include "stdafx.h"

#include "openglobject.h"

#include <fstream>
#include <sstream>
#include <iostream>

#include "logger.h"

#include "Files/filemanager.h"

namespace
{
    static const char* const DOM = "Opengl Objects";

#ifdef DEBUG
    GLenum glCheckError_(const char *file, int line)
    {
        GLenum errorCode;
        while ((errorCode = glGetError()) != GL_NO_ERROR)
        {
            std::string error;
            switch (errorCode)
            {
                case GL_INVALID_ENUM:                  error = "INVALID_ENUM"; break;
                case GL_INVALID_VALUE:                 error = "INVALID_VALUE"; break;
                case GL_INVALID_OPERATION:             error = "INVALID_OPERATION"; break;
                // Not in OpenGL ES 3.0 (Android's gl3.h), which has no matrix stacks to overflow
#ifdef GL_STACK_OVERFLOW
                case GL_STACK_OVERFLOW:                error = "STACK_OVERFLOW"; break;
                case GL_STACK_UNDERFLOW:               error = "STACK_UNDERFLOW"; break;
#endif
                case GL_OUT_OF_MEMORY:                 error = "OUT_OF_MEMORY"; break;
                case GL_INVALID_FRAMEBUFFER_OPERATION: error = "INVALID_FRAMEBUFFER_OPERATION"; break;
            }

            LOG_ERROR(DOM, error << " | " << file << " (" << line << ")");
        }
        return errorCode;
    }
#endif

}

#ifdef DEBUG
#define glCheckError() glCheckError_(__FILE__, __LINE__)
#else
#define glCheckError()
#endif


namespace pg
{
    std::string shaderPrelude()
    {
#ifdef PG_GLES
        return "#version 300 es\nprecision mediump float;\n"; // For WebGL or embedded
#else
        // Modern Windows drivers support 330 core or higher
        return "#version 330 core\n";
#endif
    }

    // Todo change this with our custom file opener
    OpenGLShaderProgram::OpenGLShaderProgram(const std::string& vertexPath, const std::string& fragmentPath)
    {
        // 1. retrieve the vertex/fragment source code from filePath
        auto vertexFile = UniversalFileAccessor::openTextFile(vertexPath);
        auto fragmentFile = UniversalFileAccessor::openTextFile(fragmentPath);

        if (vertexFile.data == "" or fragmentFile.data == "")
        {
            LOG_ERROR(DOM, "Couldn't open files to create shader: '" << vertexPath << ", " << fragmentPath << "'");
            return;
        }

        const std::string extraString = shaderPrelude();

        LOG_INFO(DOM, "Creating shader program from files: '" << vertexPath << ", " << fragmentPath << "'");
        printf("Creating shader program from files: '%s, %s'\n", vertexPath.c_str(), fragmentPath.c_str());

        auto vertexCode = extraString + vertexFile.data;
        auto fragmentCode = extraString + fragmentFile.data;

        const char* vShaderCode = vertexCode.c_str();
        const char * fShaderCode = fragmentCode.c_str();
        // 2. compile shaders
        unsigned int vertex, fragment;
        // vertex shader
        vertex = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vertex, 1, &vShaderCode, NULL);
        glCompileShader(vertex);
        checkCompileErrors(vertex, "VERTEX");
        // fragment Shader
        fragment = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(fragment, 1, &fShaderCode, NULL);
        glCompileShader(fragment);
        checkCompileErrors(fragment, "FRAGMENT");
        // shader Program
        ID = glCreateProgram();
        glAttachShader(ID, vertex);
        glAttachShader(ID, fragment);
        glLinkProgram(ID);
        checkCompileErrors(ID, "PROGRAM");
        // delete the shaders as they're linked into our program now and no longer necessary
        glDeleteShader(vertex);
        glDeleteShader(fragment);

        LOG_INFO(DOM, "Shader program created with ID: " << ID);
        printf("Shader program created with ID: %u\n", ID);

    }
    // activate the shader
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::bind() const
    {
        glUseProgram(ID);

        glCheckError();
    }
    // release the shader
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::release() const
    {
        glUseProgram(0);
    }
    // utility uniform functions
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, bool value) const
    {
        glUniform1i(glGetUniformLocation(ID, name.c_str()), (int)value);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, int value) const
    {
        glUniform1i(glGetUniformLocation(ID, name.c_str()), value);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, float value) const
    {
        glUniform1f(glGetUniformLocation(ID, name.c_str()), value);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::vec2 &value) const
    {
        glUniform2fv(glGetUniformLocation(ID, name.c_str()), 1, &value[0]);

        glCheckError();
    }
    void OpenGLShaderProgram::setUniformValue(const std::string &name, float x, float y) const
    {
        glUniform2f(glGetUniformLocation(ID, name.c_str()), x, y);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::vec3 &value) const
    {
        glUniform3fv(glGetUniformLocation(ID, name.c_str()), 1, &value[0]);

        glCheckError();
    }
    void OpenGLShaderProgram::setUniformValue(const std::string &name, float x, float y, float z) const
    {
        glUniform3f(glGetUniformLocation(ID, name.c_str()), x, y, z);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::vec4 &value) const
    {
        glUniform4fv(glGetUniformLocation(ID, name.c_str()), 1, &value[0]);

        glCheckError();
    }
    void OpenGLShaderProgram::setUniformValue(const std::string &name, float x, float y, float z, float w) const
    {
        glUniform4f(glGetUniformLocation(ID, name.c_str()), x, y, z, w);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::mat2 &mat) const
    {
        glUniformMatrix2fv(glGetUniformLocation(ID, name.c_str()), 1, GL_FALSE, &mat[0][0]);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::mat3 &mat) const
    {
        glUniformMatrix3fv(glGetUniformLocation(ID, name.c_str()), 1, GL_FALSE, &mat[0][0]);

        glCheckError();
    }
    // ------------------------------------------------------------------------
    void OpenGLShaderProgram::setUniformValue(const std::string &name, const glm::mat4 &mat) const
    {
        glUniformMatrix4fv(glGetUniformLocation(ID, name.c_str()), 1, GL_FALSE, &mat[0][0]);

        glCheckError();
    }

    void OpenGLShaderProgram::checkCompileErrors(GLuint shader, std::string type)
    {
        GLint success;
        GLchar infoLog[1024];
        if (type != "PROGRAM")
        {
            glGetShaderiv(shader, GL_COMPILE_STATUS, &success);

            if (not success)
            {
                glGetShaderInfoLog(shader, 1024, NULL, infoLog);

                Strfy error;
                error << "ERROR::SHADER_COMPILATION_ERROR of type: " << type << "\n" << &infoLog[0] << "\n -- --------------------------------------------------- -- ";

                printf("%s", error.getData().c_str());
                LOG_ERROR(DOM, error);
            }
        }
        else
        {
            glGetProgramiv(shader, GL_LINK_STATUS, &success);

            if (not success)
            {
                glGetProgramInfoLog(shader, 1024, NULL, infoLog);

                Strfy error;
                error << "ERROR::PROGRAM_LINKING_ERROR of type: " << type << "\n" << &infoLog[0] << "\n -- --------------------------------------------------- -- ";

                printf("%s", error.getData().c_str());
                LOG_ERROR(DOM, error);
            }
        }
    }

}