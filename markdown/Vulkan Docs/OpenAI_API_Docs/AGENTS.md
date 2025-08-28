Agents
======

Learn how to build agents with the OpenAI API.

Agents represent **systems that intelligently accomplish tasks**, ranging from executing simple workflows to pursuing complex, open-ended objectives.

OpenAI provides a **rich set of composable primitives that enable you to build agents**. This guide walks through those primitives, and how they come together to form a robust agentic platform.

Overview
--------

Building agents involves assembling components across several domains—such as **models, tools, knowledge and memory, audio and speech, guardrails, and orchestration**—and OpenAI provides composable primitives for each.

|Domain|Description|OpenAI Primitives|
|---|---|---|
|Models|Core intelligence capable of reasoning, making decisions, and processing different modalities.|o1, o3-mini, GPT-4.5, GPT-4o, GPT-4o-mini|
|Tools|Interface to the world, interact with environment, function calling, built-in tools, etc.|Function calling, Web search, File search, Computer use|
|Knowledge and memory|Augment agents with external and persistent knowledge.|Vector stores, File search, Embeddings|
|Audio and speech|Create agents that can understand audio and respond back in natural language.|Audio generation, realtime, Audio agents|
|Guardrails|Prevent irrelevant, harmful, or undesirable behavior.|Moderation, Instruction hierarchy (Python), Instruction hierarchy (TypeScript)|
|Orchestration|Develop, deploy, monitor, and improve agents.|Python Agents SDK, TypeScript Agents SDK, Tracing, Evaluations, Fine-tuning|
|Voice agents|Create agents that can understand audio and respond back in natural language.|Realtime API, Voice support in the Python Agents SDK, Voice support in the TypeScript Agents SDK|

Models
------

|Model|Agentic Strengths|
|---|---|
|o3 and o4-mini|Best for long-term planning, hard tasks, and reasoning.|
|GPT-4.1|Best for agentic execution.|
|GPT-4.1-mini|Good balance of agentic capability and latency.|
|GPT-4.1-nano|Best for low-latency.|

Large language models (LLMs) are at the core of many agentic systems, responsible for making decisions and interacting with the world. OpenAI’s models support a wide range of capabilities:

*   **High intelligence:** Capable of [reasoning](/docs/guides/reasoning) and planning to tackle the most difficult tasks.
*   **Tools:** [Call your functions](/docs/guides/function-calling) and leverage OpenAI's [built-in tools](/docs/guides/tools).
*   **Multimodality:** Natively understand text, images, audio, code, and documents.
*   **Low-latency:** Support for [real-time audio](/docs/guides/realtime) conversations and smaller, faster models.

For detailed model comparisons, visit the [models](/docs/models) page.

Tools
-----

Tools enable agents to interact with the world. OpenAI supports [**function calling**](/docs/guides/function-calling) to connect with your code, and [**built-in tools**](/docs/guides/tools) for common tasks like web searches and data retrieval.

|Tool|Description|
|---|---|
|Function calling|Interact with developer-defined code.|
|Web search|Fetch up-to-date information from the web.|
|File search|Perform semantic search across your documents.|
|Computer use|Understand and control a computer or browser.|
|Local shell|Execute commands on a local machine.|

Knowledge and memory
--------------------

Knowledge and memory help agents store, retrieve, and utilize information beyond their initial training data. **Vector stores** enable agents to search your documents semantically and retrieve relevant information at runtime. Meanwhile, **embeddings** represent data efficiently for quick retrieval, powering dynamic knowledge solutions and long-term agent memory. You can integrate your data using OpenAI’s [vector stores](/docs/guides/retrieval#vector-stores) and [Embeddings API](/docs/guides/embeddings).

Guardrails
----------

Guardrails ensure your agents behave safely, consistently, and within your intended boundaries—critical for production deployments. Use OpenAI’s free [Moderation API](/docs/guides/moderation) to automatically filter unsafe content. Further control your agent’s behavior by leveraging the instruction hierarchy, which prioritizes developer-defined prompts and mitigates unwanted agent behaviors.

Orchestration
-------------

Building agents is a process. OpenAI provides tools to effectively build, deploy, monitor, evaluate, and improve agentic systems.

![Agent Traces UI in OpenAI Dashboard](https://cdn.openai.com/API/docs/images/orchestration.png)

|Phase|Description|OpenAI Primitives|
|---|---|---|
|Build and deploy|Rapidly build agents, enforce guardrails, and handle conversational flows using the Agents SDK.|Agents SDK Python, Agents SDK TypeScript|
|Monitor|Observe agent behavior in real-time, debug issues, and gain insights through tracing.|Tracing|
|Evaluate and improve|Measure agent performance, identify areas for improvement, and refine your agents.|EvaluationsFine-tuning|

Get started
-----------

Python

```bash
pip install openai-agents
```

View the documentation

Check out our documentation for more information on how to get started with the Agents SDK for Python.

View the Python repository

The OpenAI Agents SDK for Python is open source. Check out our repository for implementation details and a collection of examples.

TypeScript/JavaScript

```bash
npm install @openai/agents
```

View the documentation

Check out our documentation for more information on how to get started with the Agents SDK for TypeScript.

Check out the code

The OpenAI Agents SDK for TypeScript is open source. Check out our repository for implementation details and a collection of examples.

Was this page useful?
Prompting
=========

Learn how to create prompts.

**Prompting** is the process of providing input to a model. The quality of your output often depends on how well you're able to prompt the model.

Overview
--------

Prompting is both an art and a science. OpenAI has some strategies and API design decisions to help you construct strong prompts and get consistently good results from a model. We encourage you to experiment.

### Prompts in the API

OpenAI provides a long-lived prompt object, with versioning and templating shared by all users in a project. This design lets you manage, test, and reuse prompts across your team, with one central definition across APIs, SDKs, and dashboard.

Universal prompt IDs give you flexibility to test and build. Variables and prompts share a base prompt, so when you create a new version, you can use that for [evals](/docs/guides/evals) and determine whether a prompt performs better or worse.

### Prompting tools and techniques

*   **[Prompt caching](/docs/guides/prompt-caching)**: Reduce latency by up to 80% and cost by up to 75%
*   **[Prompt engineering](/docs/guides/prompt-engineering)**: Learn strategies, techniques, and tools to construct prompts

Create a prompt
---------------

Log in and use the OpenAI dashboard to create, save, version, and share your prompts.

1.  **Start a prompt**
    
    In the [Playground](/playground), fill out the fields to create your desired prompt.
    
      
    
2.  **Add prompt variables**
    
    Variables let you inject dynamic values without changing your prompt. Use them in any message role using `{{variable}}`. For example, when creating a local weather prompt, you might add a `city` variable with the value `San Francisco`.
    
      
    
3.  **Use the prompt in your [Responses API](/docs/guides/text?api-mode=responses) call**
    
    Find your prompt ID and version number in the URL, and pass it as `prompt_id`:
    
    ```bash
    curl -s -X POST "https://api.openai.com/v1/responses" \
    -H "Content-Type: application/json" \
    -H "Authorization: Bearer $OPENAI_API_KEY" \
    -d '{
        "prompt": {
        "prompt_id": "pmpt_123",
        "variables": {
            "city": "San Francisco"
        }
        }
    }'
    ```
    
4.  **Create a new prompt version**
    
    Versions let you iterate on your prompts without overwriting existing details. You can use all versions in the API and evaluate their performance against each other. The prompt ID points to the latest published version unless you specify a version.
    
    To create a new version, edit the prompt and click **Update**. You'll receive a new prompt ID to copy and use in your Responses API calls.
    
      
    
5.  **Roll back if needed**
    
    In the [prompts dashboard](/chat), select the prompt you want to roll back. On the right, click **History**. Find the version you want to restore, and click **Restore**.
    

Refine your prompt
------------------

*   Put overall tone or role guidance in the system message; keep task-specific details and examples in user messages.
*   Combine few-shot examples into a concise YAML-style or bulleted block so they’re easy to scan and update.
*   Mirror your project structure with clear folder names so teammates can locate prompts quickly.
*   Rerun your linked eval every time you publish—catching issues early is cheaper than fixing them in production.

Next steps
----------

When you feel confident in your prompts, you might want to check out the following guides and resources.

[

Build a prompt in the Playground

Use the Playground to develop and iterate on prompts.

](/chat/edit)[

Text generation

Learn how to prompt a model to generate text.

](/docs/guides/text)[

Engineer better prompts

Learn about OpenAI's prompt engineering tools and techniques.

](/docs/guides/prompt-engineering)

Was this page useful?